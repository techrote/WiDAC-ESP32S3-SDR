/* Actual ESP-IDF adapter compiled with deterministic task/socket doubles.
 * No sockets are opened and no RF or USB hardware is accessed. */
#include <assert.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#define close fixture_close
#define fcntl fixture_fcntl
#define socket fixture_socket
#define bind fixture_bind
#define sendto fixture_sendto
#define recvfrom fixture_recvfrom
#define WIDAC_DUPLEX_EXPERIMENT 1
#include "../firmware/main/widac_reverse_audio.c"
static uint64_t checks,clock_us;
static unsigned iterations,limit,received_this_tick,opened,closed,sends,task_creates;
static bool lock_fail,inject_receive_epoch,inject_send_epoch;
static void (*task_function)(void *);
static jmp_buf leave_task;
#define CHECK(x) do {++checks;if(!(x)){fprintf(stderr,"adapter line%d: %s\n",__LINE__,#x);abort();}}while(0)
int64_t esp_timer_get_time(void){return (int64_t)clock_us;}
uint32_t esp_random(void){static uint32_t n=700;return ++n;}
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *s){s->owned=0;return s;}
BaseType_t xSemaphoreTake(SemaphoreHandle_t s,TickType_t timeout){
    CHECK(timeout==0);if(lock_fail)return 0;CHECK(!s->owned);s->owned=1;return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t s){CHECK(s->owned);s->owned=0;return pdTRUE;}
TickType_t xTaskGetTickCount(void){return (TickType_t)(clock_us/1000u);}
void vTaskDelayUntil(TickType_t *wake,TickType_t ticks){
    CHECK(ticks>0);if(++iterations>limit)longjmp(leave_task,1);
    *wake+=ticks;clock_us+=1000u;received_this_tick=0;
}
BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *),const char *name,uint32_t stack,
    void *arg,unsigned priority,TaskHandle_t *out,int core){
    CHECK(strcmp(name,"widac_reverse")==0&&stack==8192&&arg==NULL&&priority==3&&core==1);
    task_function=fn;*out=(void *)&task_function;task_creates++;return pdPASS;
}
unsigned uxTaskGetStackHighWaterMark(TaskHandle_t task){CHECK(task!=NULL);return 4096;}
int fixture_close(int fd){CHECK(fd==10);closed++;return 0;}
int fixture_fcntl(int fd,int command,...){CHECK(fd==10&&command==F_SETFL);return 0;}
int fixture_socket(int domain,int type,int protocol){
    CHECK(domain==AF_INET&&type==SOCK_DGRAM&&protocol==IPPROTO_UDP);opened++;return 10;
}
int fixture_bind(int fd,const struct sockaddr *address,socklen_t n){
    const struct sockaddr_in *a=(const struct sockaddr_in *)address;
    CHECK(fd==10&&n==sizeof(*a)&&a->sin_port==htons(WIDAC_REVERSE_PORT));return 0;
}
int fixture_recvfrom(int fd,void *buffer,size_t size,int flags,struct sockaddr *address,socklen_t *n){
    CHECK(fd==10&&size==WIDAC_PACKET_BYTES+1u&&flags==0);
    if(received_this_tick++ || iterations%5u!=1u){errno=EAGAIN;return -1;}
    struct sockaddr_in *a=(struct sockaddr_in *)address;
    a->sin_family=AF_INET;a->sin_port=htons(WIDAC_REVERSE_PORT);a->sin_addr.s_addr=inet_addr("192.168.4.2");
    *n=sizeof(*a);
    uint8_t pcm[WIDAC_PACKET_PCM_BYTES];memset(pcm,0x24,sizeof(pcm));
    uint32_t seq=(iterations-1u)/5u;
    size_t bytes=widac_packet_encode(buffer,size,987,seq,(uint64_t)seq*240u,clock_us,pcm,240);
    if(inject_receive_epoch){inject_receive_epoch=false;widac_reverse_audio_peer_changed();}
    return (int)bytes;
}
int fixture_sendto(int fd,const void *buffer,size_t size,int flags,const struct sockaddr *address,socklen_t n){
    const struct sockaddr_in *a=(const struct sockaddr_in *)address;widac_packet_view_t packet;
    CHECK(fd==10&&flags==0&&size==WIDAC_PACKET_BYTES&&n==sizeof(*a));
    CHECK(a->sin_addr.s_addr==inet_addr("192.168.4.1")&&a->sin_port==htons(WIDAC_REVERSE_PORT));
    CHECK(widac_packet_decode(buffer,size,&packet));sends++;
    if(inject_send_epoch){inject_send_epoch=false;widac_reverse_audio_peer_changed();}
    return (int)size;
}
static void reset_fixture(void){
    memset(&s_core,0,sizeof(s_core));memset(&s_lock_storage,0,sizeof(s_lock_storage));
    s_lock=NULL;s_task=NULL;s_peer=NULL;s_source_board=false;s_service_max_us=0;
    atomic_store(&s_initialized,false);atomic_store(&s_active,false);
    atomic_store(&s_requested_epoch,0);atomic_store(&s_input_epoch,0);
    atomic_store(&s_sent,0);atomic_store(&s_send_errors,0);atomic_store(&s_invalid,0);
    atomic_store(&s_wrong_peer,0);atomic_store(&s_socket_errors,0);
    atomic_store(&s_lock_misses,0);atomic_store(&s_lock_zeros,0);atomic_store(&s_lock_rejected,0);
    atomic_store(&s_invalid_callback,0);atomic_store(&s_epoch_reopens,0);
    atomic_store(&s_generation_discarded,0);atomic_store(&s_post_enqueue_epoch,0);
    atomic_store(&s_wire_lock_rejected,0);atomic_store(&s_service_lock_misses,0);
    clock_us=0;iterations=0;opened=0;closed=0;sends=0;task_creates=0;
    lock_fail=false;inject_receive_epoch=false;inject_send_epoch=false;task_function=NULL;
}
static void execute(unsigned ticks){
    limit=iterations+ticks;
    if(!setjmp(leave_task))task_function(NULL);
    CHECK(!s_lock_storage.owned);
}

int main(void){
    static widac_frame_ring_t ring;static widac_jitter_t jitter;
    static _Atomic bool peer;
    int16_t pcm[2050];size_t bytes=0;widac_reverse_snapshot_t snapshot;
    reset_fixture();atomic_store(&peer,true);
    CHECK(widac_reverse_audio_init(true,&ring,&jitter,&peer)==ESP_OK);
    CHECK(widac_reverse_audio_init(true,&ring,&jitter,&peer)==ESP_ERR_INVALID_STATE);
    widac_reverse_audio_stream_changed(true,true);
    uint32_t generation=widac_reverse_audio_epoch();
    widac_reverse_audio_stream_changed(false,true);CHECK(widac_reverse_audio_epoch()==generation);
    lock_fail=true;memset(pcm,0x55,1920);
    CHECK(widac_reverse_audio_capture((uint8_t *)pcm,1920,&bytes)==ESP_OK&&bytes==1920);
    for(unsigned i=0;i<960;i++)CHECK(pcm[i]==0);
    lock_fail=false;
    CHECK(widac_reverse_audio_capture((uint8_t *)pcm,1920,&bytes)==ESP_OK);
    CHECK(s_core.stats.capture_priming_zero_frames==480);
    pcm[0]=1234;bytes=1920;
    CHECK(widac_reverse_audio_capture((uint8_t *)pcm,4100,&bytes)==ESP_ERR_INVALID_ARG);
    CHECK(bytes==0&&pcm[0]==1234&&atomic_load(&s_invalid_callback)==1);
    int16_t sentinel[2]={1234,-1234};bytes=99;
    CHECK(widac_reverse_audio_capture((uint8_t *)sentinel,SIZE_MAX,&bytes)==ESP_ERR_INVALID_ARG);
    CHECK(bytes==0&&sentinel[0]==1234&&sentinel[1]==-1234);
    CHECK(widac_reverse_audio_start()==ESP_OK&&task_creates==1);
    CHECK(widac_reverse_audio_start()==ESP_ERR_INVALID_STATE);
    inject_receive_epoch=true;execute(16);
    CHECK(widac_reverse_audio_snapshot(&snapshot));
    CHECK(snapshot.generation_discarded_packets==1);
    CHECK(snapshot.socket_epoch_reopens==1&&opened==2&&closed==1);
    CHECK(snapshot.audio.rx_packets_seen==3&&snapshot.audio.rx_packets_accepted==3);
    CHECK(snapshot.callback_lock_zero_frames==480&&snapshot.callback_lock_misses==1);
    CHECK(widac_reverse_core_accounting(&s_core));
    CHECK(snapshot.stack_low_water_bytes==4096); /* Mock value, never target evidence. */
    reset_fixture();atomic_store(&peer,true);
    CHECK(widac_reverse_audio_init(false,&ring,NULL,&peer)==ESP_OK);
    widac_reverse_audio_stream_changed(false,true);
    memset(pcm,0x19,4096);
    CHECK(widac_reverse_audio_playback((uint8_t *)pcm,4096)==ESP_OK);
    CHECK(s_core.stats.usb_input_frames==1024);
    CHECK(widac_reverse_audio_playback((uint8_t *)sentinel,SIZE_MAX)==ESP_ERR_INVALID_ARG);
    CHECK(sentinel[0]==1234&&sentinel[1]==-1234&&s_core.stats.usb_input_frames==1024);
    lock_fail=true;
    CHECK(widac_reverse_audio_playback((uint8_t *)pcm,1920)==ESP_OK);
    lock_fail=false;CHECK(atomic_load(&s_lock_rejected)==480);
    CHECK(widac_reverse_audio_start()==ESP_OK);
    inject_send_epoch=true;execute(4);
    CHECK(widac_reverse_audio_snapshot(&snapshot));
    CHECK(snapshot.wire_packets_sent==1&&sends==1);
    CHECK(snapshot.post_enqueue_epoch_packets==1);
    CHECK(snapshot.audio.ring_discarded_frames>0);
    CHECK(snapshot.socket_epoch_reopens==1);
    CHECK(snapshot.callback_lock_rejected_frames==480);
    CHECK(widac_reverse_core_accounting(&s_core));
    printf("REVERSE_ADAPTER {\"status\":\"PASS-scoped-host\",\"assertions\":%llu,\"old_socket_generation_discard\":true,\"post_send_generation_crossing_retained\":true,\"callback_lock_pressure_accounted\":true,\"startup_zero_accounted\":true,\"physical_execution\":false,\"target_stack_measured\":false}\n",(unsigned long long)checks);
    return 0;
}

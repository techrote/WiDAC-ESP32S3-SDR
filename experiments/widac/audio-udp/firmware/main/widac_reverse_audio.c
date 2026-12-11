#include "widac_reverse_audio.h"
#if WIDAC_DUPLEX_EXPERIMENT
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <string.h>
#include <unistd.h>
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

static const char *TAG="widac_reverse_v1";
static widac_reverse_core_t s_core;
static StaticSemaphore_t s_lock_storage;
static SemaphoreHandle_t s_lock;
static TaskHandle_t s_task;
static bool s_source_board;
static const _Atomic bool *s_peer;
static _Atomic bool s_initialized,s_active;
static _Atomic uint32_t s_requested_epoch,s_input_epoch;
static _Atomic uint32_t s_sent,s_send_errors,s_invalid,s_wrong_peer,s_socket_errors;
static _Atomic uint32_t s_lock_misses,s_lock_zeros,s_lock_rejected,s_invalid_callback;
static _Atomic uint32_t s_epoch_reopens,s_generation_discarded,s_post_enqueue_epoch,s_wire_lock_rejected,s_service_lock_misses;
static uint32_t s_service_max_us;
static uint8_t s_wire[WIDAC_PACKET_BYTES+1u];

static bool lock_now(void) {return s_lock&&xSemaphoreTake(s_lock,0)==pdTRUE;}
static void unlock(void) {(void)xSemaphoreGive(s_lock);}
static uint64_t now_us(void) {return (uint64_t)esp_timer_get_time();}
static void sync_epoch(uint64_t now) {
    uint32_t epoch=atomic_load_explicit(&s_requested_epoch,memory_order_acquire);
    bool active=atomic_load_explicit(&s_active,memory_order_acquire)&&atomic_load_explicit(s_peer,memory_order_acquire);
    if(s_core.epoch!=epoch)widac_reverse_core_reset(&s_core,epoch,esp_random(),active,now);
    else s_core.active=active;
}
esp_err_t widac_reverse_audio_init(bool source,widac_frame_ring_t *ring,widac_jitter_t *jitter,const _Atomic bool *peer) {
    if(!peer||atomic_load(&s_initialized))return ESP_ERR_INVALID_STATE;
    if(!widac_reverse_core_init(&s_core,!source,ring,jitter))return ESP_ERR_INVALID_ARG;
    s_source_board=source;s_peer=peer;
    s_lock=xSemaphoreCreateMutexStatic(&s_lock_storage);
    if(!s_lock)return ESP_ERR_NO_MEM;
    atomic_store(&s_requested_epoch,1);atomic_store(&s_input_epoch,1);
    atomic_store_explicit(&s_initialized,true,memory_order_release);
    return ESP_OK;
}
void widac_reverse_audio_peer_changed(void) {
    if(!atomic_load_explicit(&s_initialized,memory_order_acquire))return;
    atomic_fetch_add_explicit(&s_requested_epoch,1,memory_order_acq_rel);
    atomic_fetch_add_explicit(&s_input_epoch,1,memory_order_acq_rel);
}
void widac_reverse_audio_stream_changed(bool capture,bool active) {
    if(!atomic_load_explicit(&s_initialized,memory_order_acquire)||capture!=s_source_board)return;
    if(atomic_exchange_explicit(&s_active,active,memory_order_acq_rel)!=active)widac_reverse_audio_peer_changed();
}
uint32_t widac_reverse_audio_epoch(void) {return atomic_load_explicit(&s_input_epoch,memory_order_acquire);}
esp_err_t widac_reverse_audio_playback(uint8_t *buffer,size_t length) {
    if(!buffer||s_source_board||!atomic_load(&s_initialized))return ESP_ERR_INVALID_STATE;
    if(length>(size_t)WIDAC_REVERSE_MAX_CALLBACK_FRAMES*WIDAC_FRAME_BYTES||
        length%WIDAC_FRAME_BYTES||((uintptr_t)buffer&1u)) {
        atomic_fetch_add(&s_invalid_callback,1);return ESP_ERR_INVALID_ARG;
    }
    uint32_t frames=(uint32_t)(length/WIDAC_FRAME_BYTES);
    if(!lock_now()) {
        atomic_fetch_add(&s_lock_misses,1);atomic_fetch_add(&s_lock_rejected,frames);return ESP_OK;
    }
    sync_epoch(now_us());
    widac_reverse_core_write(&s_core,(const int16_t *)buffer,frames);unlock();return ESP_OK;
}
esp_err_t widac_reverse_audio_capture(uint8_t *buffer,size_t length,size_t *bytes_read) {
    if(!buffer||!bytes_read||!s_source_board||!atomic_load(&s_initialized))return ESP_ERR_INVALID_STATE;
    *bytes_read=0;
    if(length>(size_t)WIDAC_REVERSE_MAX_CALLBACK_FRAMES*WIDAC_FRAME_BYTES||
        length%WIDAC_FRAME_BYTES||((uintptr_t)buffer&1u)) {
        atomic_fetch_add(&s_invalid_callback,1);return ESP_ERR_INVALID_ARG;
    }
    uint32_t frames=(uint32_t)(length/WIDAC_FRAME_BYTES);
    memset(buffer,0,length);*bytes_read=length;
    if(!lock_now()) {
        atomic_fetch_add(&s_lock_misses,1);atomic_fetch_add(&s_lock_zeros,frames);return ESP_OK;
    }
    sync_epoch(now_us());
    widac_reverse_core_capture(&s_core,(int16_t *)buffer,frames);unlock();return ESP_OK;
}
bool widac_reverse_audio_snapshot(widac_reverse_snapshot_t *out) {
    if(!out||!atomic_load(&s_initialized)||!lock_now())return false;
    out->audio=s_core.stats;out->service_max_us=s_service_max_us;unlock();
    out->wire_packets_sent=atomic_load(&s_sent);out->wire_send_errors=atomic_load(&s_send_errors);
    out->wire_invalid_packets=atomic_load(&s_invalid);out->wire_wrong_peer_packets=atomic_load(&s_wrong_peer);
    out->socket_errors=atomic_load(&s_socket_errors);out->callback_lock_misses=atomic_load(&s_lock_misses);
    out->callback_lock_zero_frames=atomic_load(&s_lock_zeros);out->callback_lock_rejected_frames=atomic_load(&s_lock_rejected);
    out->invalid_callback_calls=atomic_load(&s_invalid_callback);out->input_epoch=widac_reverse_audio_epoch();
    out->stack_low_water_bytes=s_task?(uint32_t)uxTaskGetStackHighWaterMark(s_task):0;
    out->socket_epoch_reopens=atomic_load(&s_epoch_reopens);
    out->generation_discarded_packets=atomic_load(&s_generation_discarded);
    out->post_enqueue_epoch_packets=atomic_load(&s_post_enqueue_epoch);
    out->wire_lock_rejected_packets=atomic_load(&s_wire_lock_rejected);
    out->service_lock_misses=atomic_load(&s_service_lock_misses);
    return true;
}

static int open_socket(void) {
    int fd=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
    if(fd<0)return -1;
    struct sockaddr_in local={0};local.sin_family=AF_INET;
    local.sin_port=htons(WIDAC_REVERSE_PORT);local.sin_addr.s_addr=htonl(INADDR_ANY);
    if(bind(fd,(const struct sockaddr *)&local,sizeof(local))||fcntl(fd,F_SETFL,O_NONBLOCK)<0) {
        close(fd);return -1;
    }
    return fd;
}
static void reverse_task(void *context) {
    (void)context;
    int fd=-1;uint32_t socket_epoch=0;
    uint64_t retry_at=0,next_send=now_us()+2500u,next_log=now_us()+10000000u;
    TickType_t wake=xTaskGetTickCount(),period=pdMS_TO_TICKS(1);
    if(!period)period=1;
    struct sockaddr_in peer={0};peer.sin_family=AF_INET;peer.sin_port=htons(WIDAC_REVERSE_PORT);
    peer.sin_addr.s_addr=inet_addr(s_source_board?"192.168.4.2":"192.168.4.1");
    for(;;) {
        vTaskDelayUntil(&wake,period);
        uint64_t begin=now_us(),now=begin;
        uint32_t requested=atomic_load_explicit(&s_requested_epoch,memory_order_acquire);
        bool connected=atomic_load_explicit(s_peer,memory_order_acquire);
        /* Flush kernel-owned old datagrams on epoch. Their discarded byte count
         * is unknown and cannot be called successfully delivered audio. */
        if(socket_epoch!=requested) {
            if(fd>=0){close(fd);fd=-1;atomic_fetch_add(&s_epoch_reopens,1);}
            socket_epoch=requested;retry_at=now;
        }
        if(fd<0&&connected&&now>=retry_at) {
            fd=open_socket();retry_at=now+1000000u;
            if(fd<0)atomic_fetch_add(&s_socket_errors,1);
        }
        if(lock_now()){sync_epoch(now);unlock();}

        if(fd>=0&&connected&&!s_source_board&&now>=next_send) {
            if(now-next_send>10000u)next_send=now;
            next_send+=5000u;
            size_t bytes=0;uint32_t generation=0;
            if(lock_now()) {
                sync_epoch(now);generation=s_core.epoch;
                bytes=widac_reverse_core_packet(&s_core,s_wire,sizeof(s_wire),now);
                unlock();
            }
            if(bytes&&generation==atomic_load_explicit(&s_requested_epoch,memory_order_acquire)) {
                int sent=sendto(fd,s_wire,bytes,0,(const struct sockaddr *)&peer,sizeof(peer));
                if(sent==(int)bytes)atomic_fetch_add(&s_sent,1);
                else atomic_fetch_add(&s_send_errors,1);
                if(generation!=atomic_load_explicit(&s_requested_epoch,memory_order_acquire))atomic_fetch_add(&s_post_enqueue_epoch,1);
            } else if(bytes)atomic_fetch_add(&s_generation_discarded,1);
        } else if(fd>=0&&connected&&s_source_board) {
            for(unsigned n=0;n<4u;n++) {
                struct sockaddr_in from={0};socklen_t size=sizeof(from);
                int got=recvfrom(fd,s_wire,sizeof(s_wire),0,(struct sockaddr *)&from,&size);
                if(got<0) {
                    if(errno!=EAGAIN&&errno!=EWOULDBLOCK)atomic_fetch_add(&s_socket_errors,1);
                    break;
                }
                if(from.sin_addr.s_addr!=peer.sin_addr.s_addr||from.sin_port!=peer.sin_port) {
                    atomic_fetch_add(&s_wrong_peer,1);continue;
                }
                widac_packet_view_t packet;
                if(!widac_packet_decode(s_wire,(size_t)got,&packet)) {
                    atomic_fetch_add(&s_invalid,1);continue;
                }
                if(lock_now()) {
                    /* The socket belongs to one epoch. Never adopt a datagram
                     * dequeued before a concurrent endpoint/peer transition. */
                    uint32_t before=atomic_load_explicit(&s_requested_epoch,memory_order_acquire);
                    if(socket_epoch!=before)atomic_fetch_add(&s_generation_discarded,1);
                    else {
                        sync_epoch(now);
                        if(s_core.epoch!=socket_epoch)atomic_fetch_add(&s_generation_discarded,1);
                        else {
                            unsigned accepted=widac_reverse_core_accept(&s_core,&packet,now);
                            if(accepted==2u)atomic_fetch_add_explicit(&s_input_epoch,1,memory_order_acq_rel);
                            if(socket_epoch!=atomic_load_explicit(&s_requested_epoch,memory_order_acquire)) {
                                /* Count the accepted input and its lifecycle
                                 * discard; pending USB PCM is epoch-fenced. */
                                sync_epoch(now);atomic_fetch_add(&s_generation_discarded,1);
                            }
                        }
                    }
                    unlock();
                } else atomic_fetch_add(&s_wire_lock_rejected,1);
            }
            if(lock_now()) {
                sync_epoch(now);(void)widac_reverse_core_service(&s_core,now);unlock();
            } else atomic_fetch_add(&s_service_lock_misses,1);
        }

        uint32_t elapsed=(uint32_t)(now_us()-begin);
        if(lock_now()){if(elapsed>s_service_max_us)s_service_max_us=elapsed;unlock();}
        if(now>=next_log) {
            next_log=now+10000000u;widac_reverse_snapshot_t snapshot;
            if(widac_reverse_audio_snapshot(&snapshot)) {
                ESP_LOGI(TAG,"v=1 source_board=%u epoch=%"PRIu32" sent=%"PRIu32" send_error=%"PRIu32
                    " rx=%"PRIu64" missing=%"PRIu64" ring_zero=%"PRIu64" lock_zero=%"PRIu32
                    " lock_drop=%"PRIu32" service_max_us=%"PRIu32" stack_low=%"PRIu32,
                    (unsigned)s_source_board,snapshot.input_epoch,snapshot.wire_packets_sent,snapshot.wire_send_errors,
                    snapshot.audio.rx_packets_accepted,snapshot.audio.rx_generated_gap_packets,
                    snapshot.audio.capture_hard_zero_frames,snapshot.callback_lock_zero_frames,
                    snapshot.callback_lock_rejected_frames,snapshot.service_max_us,snapshot.stack_low_water_bytes);
                ESP_LOGI(TAG,"v=1 epoch=%"PRIu32" reopen=%"PRIu32" generation_discard=%"PRIu32
                    " post_enqueue_epoch=%"PRIu32" wire_lock_drop=%"PRIu32" service_lock_miss=%"PRIu32
                    " invalid_callback_calls=%"PRIu32" wire_invalid=%"PRIu32" wrong_peer=%"PRIu32
                    " socket_error=%"PRIu32" tx_prime_zero=%"PRIu64" tx_hard_zero=%"PRIu64
                    " rx_ring_drop=%"PRIu64" ring_discard=%"PRIu64,
                    snapshot.input_epoch,snapshot.socket_epoch_reopens,snapshot.generation_discarded_packets,
                    snapshot.post_enqueue_epoch_packets,snapshot.wire_lock_rejected_packets,snapshot.service_lock_misses,
                    snapshot.invalid_callback_calls,snapshot.wire_invalid_packets,snapshot.wire_wrong_peer_packets,
                    snapshot.socket_errors,snapshot.audio.tx_priming_zero_frames,snapshot.audio.tx_source_underflow_frames,
                    snapshot.audio.rx_ring_drop_frames,snapshot.audio.ring_discarded_frames);
            }
        }
    }
}
esp_err_t widac_reverse_audio_start(void) {
    if(!atomic_load(&s_initialized)||s_task)return ESP_ERR_INVALID_STATE;
    /* ESP-IDF stack depth is bytes: one bounded startup allocation; no application
     * streaming allocations. Priority3 stays below primary audio/network work. */
    BaseType_t result=xTaskCreatePinnedToCore(reverse_task,"widac_reverse",8192,NULL,3,&s_task,1);
    return result==pdPASS?ESP_OK:ESP_ERR_NO_MEM;
}
#endif

#include "firmware-stubs/firmware_test_platform.h"
/* Compile the production adapter, not a reimplementation. SDK functions above
 * are deterministic test doubles; this is not a USB or scheduler emulation. */
#include "../firmware/components/usb_device_uac/usb_device_uac.c"
static unsigned test_count;
#define CHECK(x) do {++test_count; if(!(x)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);exit(1);}} while(0)
static uint32_t epoch;
static unsigned callback_calls;
static unsigned callback_fault;
static uint8_t sample_byte;
static unsigned speaker_calls, speaker_fault;
static uint8_t speaker_before[8], speaker_after[8];
static size_t speaker_lengths[8];
static bool first_mic_notice, first_spk_notice;
static size_t first_mic_format_bytes, first_spk_format_bytes;
static void stream_notice(uac_stream_direction_t direction,bool active,void *ctx){
    (void)ctx;
    if(!active)return;
    if(direction==UAC_STREAM_CAPTURE&&!first_mic_notice){
        first_mic_notice=true;first_mic_format_bytes=s_uac_device->mic_bytes_per_ms;
    }
    if(direction==UAC_STREAM_PLAYBACK&&!first_spk_notice){
        first_spk_notice=true;first_spk_format_bytes=s_uac_device->spk_bytes_per_ms;
    }
}
#if WIDAC_UAC_MIC_EPOCH
static void change_epoch_on_write(void){++epoch;}
#endif
static uint32_t input_epoch(void *ctx){(void)ctx;return epoch;}
static esp_err_t input(uint8_t *out,size_t length,size_t *read,void *ctx){
    (void)ctx;++callback_calls;memset(out,++sample_byte,length);*read=length;
    if(callback_fault==1){++epoch;}
    if(callback_fault==2){uac_device_notify_bus_event(UAC_DEVICE_BUS_SUSPENDED);uac_device_notify_bus_event(UAC_DEVICE_BUS_RESUMED);}
    if(callback_fault==3)return ESP_FAIL;
    if(callback_fault==4)*read=length+1;
    return ESP_OK;
}
static void speaker_irq(void){
    fixture_isr=true;
    CHECK(tud_audio_rx_done_isr(0,192,0,1,1));
    fixture_isr=false;
    CHECK(fixture_lock_depth==0);
#if WIDAC_UAC_MIC_EPOCH || WIDAC_UAC_SPK_HANDOFF
    CHECK(fixture_task_api_in_isr==0);
#endif
}
static esp_err_t output(uint8_t *data,size_t length,void *ctx){
    (void)ctx;
    CHECK(!fixture_isr&&fixture_lock_depth==0);
    const unsigned at=speaker_calls++;
    CHECK(at<8&&length>0);
    speaker_before[at]=data[0];speaker_lengths[at]=length;
    if(at==0&&speaker_fault){
        if(speaker_fault==3){
            uac_device_notify_bus_event(UAC_DEVICE_BUS_SUSPENDED);
            uac_device_notify_bus_event(UAC_DEVICE_BUS_RESUMED);
        }else{
            fixture_spk_available=192;fixture_spk_byte=2;speaker_irq();
            if(speaker_fault==2){fixture_spk_available=192;fixture_spk_byte=3;speaker_irq();}
        }
    }
    speaker_after[at]=data[0];
    return ESP_OK;
}
static void reset_fixture(void){
    if(s_uac_device){free(s_uac_device);s_uac_device=NULL;}
    fixture_fifo.used=0;fixture_fifo.depth=CFG_TUD_AUDIO_FUNC_1_EP_IN_SW_BUF_SZ;
    fixture_accepted_size=0;fixture_accept_limit=UINT32_MAX;fixture_no_fifo=false;fixture_on_write=NULL;
    fixture_notifications=0;fixture_lock_depth=0;fixture_isr=false;fixture_isr_notifications=0;fixture_task_api_in_isr=0;epoch=1;callback_calls=0;callback_fault=0;sample_byte=0;
    speaker_calls=0;speaker_fault=0;fixture_spk_available=0;fixture_spk_byte=0;
    first_mic_notice=false;first_spk_notice=false;first_mic_format_bytes=0;first_spk_format_bytes=0;
    memset(speaker_before,0,sizeof(speaker_before));memset(speaker_after,0,sizeof(speaker_after));
    uac_device_config_t cfg={.skip_tinyusb_init=true,.output_cb=output,.input_cb=input,.input_epoch_cb=input_epoch,.stream_state_cb=stream_notice,.spk_itf_num=1,.mic_itf_num=2};
    CHECK(uac_device_init(&cfg)==ESP_OK);
    tusb_control_request_t open={.wIndex=2,.wValue=1};
    CHECK(tud_audio_set_itf_cb(0,&open));
    CHECK(first_mic_notice);
#if WIDAC_UAC_MIC_EPOCH
    CHECK(first_mic_format_bytes==192);
#else
    CHECK(first_mic_format_bytes==0); /* Historical publication order remains a negative. */
#endif
}
static void produce_once(void){
    fixture_running_task=true;fixture_task_waits=0;
    if(!setjmp(fixture_task_return))usb_mic_task(NULL);
    fixture_running_task=false;CHECK(fixture_lock_depth==0);
}
static void prepare_speaker(void){
    tusb_control_request_t open={.wIndex=1,.wValue=1};
    CHECK(tud_audio_set_itf_cb(0,&open));
    CHECK(first_spk_notice);
#if WIDAC_UAC_SPK_HANDOFF
    CHECK(first_spk_format_bytes==192);
#else
    CHECK(first_spk_format_bytes==0);
#endif
    fixture_now_us+=1000000;
    fixture_spk_available=0;speaker_irq(); /* source-derived new-play clear */
    fixture_spk_available=960;fixture_spk_byte=1;speaker_irq();
}
static void speaker_once(void){
    fixture_running_task=true;fixture_task_waits=0;
    if(!setjmp(fixture_task_return))usb_spk_task(NULL);
    fixture_running_task=false;CHECK(fixture_lock_depth==0);
}
static void drain_endpoint(void){
    fixture_isr=true;
    CHECK(tud_audio_tx_done_isr(0,192,0,0x81,1));
    fixture_isr=false;
    CHECK(fixture_lock_depth==0);
#if WIDAC_UAC_MIC_EPOCH || WIDAC_UAC_SPK_HANDOFF
    CHECK(fixture_task_api_in_isr==0);
#endif
}
int main(void){
    widac_mic_recovery_window_t window={0};
    widac_mic_recovery_window_note_need(&window,100,true);
    widac_mic_recovery_window_note_need(&window,3099,true);
    CHECK(!widac_mic_recovery_window_boosted(&window,3099));
    widac_mic_recovery_window_note_need(&window,3100,true);
    CHECK(widac_mic_recovery_window_boosted(&window,3100));
    CHECK(window.activations==1);
    widac_mic_recovery_window_note_need(&window,253100,true);
    CHECK(!widac_mic_recovery_window_boosted(&window,253100));
    CHECK(window.activations==1); /* Continuous need cannot retrigger forever. */
    widac_mic_recovery_window_note_need(&window,253101,false);
    widac_mic_recovery_window_note_need(&window,253102,true);
    widac_mic_recovery_window_note_need(&window,256102,true);
    CHECK(window.activations==2&&widac_mic_recovery_window_boosted(&window,256102));
    widac_mic_recovery_window_reset(&window);
    CHECK(!widac_mic_recovery_window_boosted(&window,256103)&&window.activations==2);
    const uint64_t near_wrap=UINT64_MAX-1000u;
    widac_mic_recovery_window_note_need(&window,near_wrap,true);
    widac_mic_recovery_window_note_need(&window,near_wrap+3000u,true);
    CHECK(widac_mic_recovery_window_boosted(&window,near_wrap+252999u));
    CHECK(!widac_mic_recovery_window_boosted(&window,near_wrap+253000u));
    widac_mic_recovery_window_note_need(&window,50,true); /* Backward clock reset. */
    CHECK(!widac_mic_recovery_window_boosted(&window,50));

    CHECK(widac_mic_service_can_produce(4312,2392,1920,192,false));
    CHECK(!widac_mic_service_can_produce(4312,2393,1920,192,false));
    CHECK(widac_mic_service_can_produce(4312,1292,1920,192,true));
    CHECK(!widac_mic_service_can_produce(4312,1293,1920,192,true));
    CHECK(!widac_mic_service_can_produce(4312,4313,1920,192,true));
    CHECK(!widac_mic_service_can_produce(4312,0,8192,192,true));
    CHECK(!widac_mic_service_can_produce(4312,0,1920,0,true));
    reset_fixture();
#if CONFIG_UAC_MIC_PREFILL_ON_START
    CHECK(fixture_accepted_size==2156); /* Original half-FIFO prefill is retained. */
#else
    CHECK(fixture_accepted_size==0);
#endif
    fixture_fifo.used=0;fixture_accepted_size=0;
    produce_once();CHECK(callback_calls==1);CHECK(s_uac_device->mic_data_size==1920);
    produce_once();
#if WIDAC_UAC_MIC_DEMAND
    CHECK(callback_calls==1); /* Outstanding PCM may not be overwritten. */
#else
    CHECK(callback_calls==2); /* Retained negative baseline, not a pass claim. */
#endif
    drain_endpoint();CHECK(fixture_accepted_size==1920);
#if WIDAC_UAC_MIC_DEMAND
    CHECK(fixture_accepted[0]==1);
#else
    CHECK(fixture_accepted[0]==2); /* Block 1 was overwritten by legacy service. */
#endif
    CHECK(s_uac_device->mic_data_size==0);
#if WIDAC_UAC_MIC_DEMAND
#if WIDAC_UAC_MIC_CENTERED
    CHECK(fixture_isr_notifications==0); /* No above-setpoint refill demand. */
    fixture_fifo.used=0;drain_endpoint();
#endif
    CHECK(fixture_isr_notifications>0);
#endif
    reset_fixture();fixture_fifo.used=fixture_fifo.depth;
    produce_once();
#if WIDAC_UAC_MIC_DEMAND
    CHECK(callback_calls==0); /* Full FIFO cannot advance source consumption. */
#else
    CHECK(callback_calls==1);
#endif
    reset_fixture();fixture_fifo.used=0;fixture_accepted_size=0;
    callback_fault=1;produce_once();
#if WIDAC_UAC_MIC_EPOCH
    CHECK(s_uac_device->mic_data_size==0);
    CHECK(s_uac_device->mic_service.rejected_callback_bytes==1920);
#else
    CHECK(s_uac_device->mic_data_size==1920); /* Old epoch was published. */
#endif
    reset_fixture();fixture_fifo.used=0;fixture_accepted_size=0;
    callback_fault=2;produce_once();
#if WIDAC_UAC_MIC_EPOCH
    CHECK(s_uac_device->mic_data_size==0);
    CHECK(s_uac_device->mic_service.rejected_callback_bytes==1920);
#else
    CHECK(s_uac_device->mic_data_size==1920); /* In-flight stop/resume publish. */
#endif
    reset_fixture();fixture_fifo.used=0;fixture_accepted_size=0;
    produce_once();fixture_accept_limit=1000;drain_endpoint();
#if WIDAC_UAC_MIC_DEMAND
    CHECK(s_uac_device->mic_data_size==920);CHECK(s_uac_device->mic_service.pending_offset==1000);
    fixture_fifo.used=0;fixture_accept_limit=UINT32_MAX;drain_endpoint();
    CHECK(fixture_accepted_size==1920);CHECK(s_uac_device->mic_data_size==0);
    for(size_t n=0;n<1920;++n)CHECK(fixture_accepted[n]==1);
#else
    CHECK(s_uac_device->mic_data_size==0);CHECK(fixture_accepted_size==1000); /* Dropped suffix. */
#endif
#if WIDAC_UAC_MIC_EPOCH
    reset_fixture();fixture_fifo.used=0;fixture_accepted_size=0;produce_once();
    fixture_on_write=change_epoch_on_write;drain_endpoint();
    CHECK(s_uac_device->mic_service.cross_epoch_queued_bytes==1920);
    CHECK(fixture_accepted_size==1920); /* Boundary is detected, not retracted. */
    CHECK(s_uac_device->mic_service.input_epoch==epoch);
    reset_fixture();fixture_fifo.used=0;produce_once();++epoch;drain_endpoint();
    CHECK(s_uac_device->mic_data_size==0);CHECK(s_uac_device->mic_service.discarded_epoch_bytes==1920);
    reset_fixture();fixture_fifo.used=0;callback_fault=3;produce_once();
    CHECK(s_uac_device->mic_service.callback_errors==1);CHECK(s_uac_device->mic_data_size==0);
    reset_fixture();fixture_fifo.used=0;callback_fault=4;produce_once();
    CHECK(s_uac_device->mic_service.rejected_callback_bytes==1921);CHECK(s_uac_device->mic_data_size==0);
    reset_fixture();fixture_fifo.used=0;produce_once();uac_device_notify_bus_event(UAC_DEVICE_BUS_UNMOUNTED);drain_endpoint();
    CHECK(s_uac_device->mic_data_size==0);CHECK(s_uac_device->mic_service.discarded_epoch_bytes==1920);
#endif
#if WIDAC_UAC_MIC_HYBRID
    reset_fixture();fixture_fifo.used=0;fixture_accepted_size=0;
    drain_endpoint();
    fixture_now_us+=2999;drain_endpoint();
    CHECK(!widac_mic_recovery_window_boosted(&s_uac_device->mic_recovery,(uint64_t)fixture_now_us));
    fixture_now_us+=1;drain_endpoint();
    CHECK(widac_mic_recovery_window_boosted(&s_uac_device->mic_recovery,(uint64_t)fixture_now_us));
    fixture_fifo.used=2000;produce_once(); /* Capacity allows; centered would hold. */
    CHECK(callback_calls==1&&s_uac_device->mic_data_size==1920);
    widac_mic_recovery_window_t recovery_snapshot;
    CHECK(uac_device_mic_recovery_snapshot(&recovery_snapshot));
    CHECK(recovery_snapshot.activations==1);
    ++epoch;drain_endpoint();
    CHECK(!widac_mic_recovery_window_boosted(&s_uac_device->mic_recovery,(uint64_t)fixture_now_us));
    CHECK(s_uac_device->mic_service.discarded_epoch_bytes==1920);
#endif
    /* An actual RX IRQ while output_cb reads must never mutate its slot. */
    reset_fixture();prepare_speaker();speaker_fault=1;speaker_once();
    CHECK(speaker_before[0]==1);
#if WIDAC_UAC_SPK_HANDOFF
    CHECK(speaker_after[0]==1&&speaker_calls==2);
    CHECK(speaker_before[1]==2&&speaker_after[1]==2);
    CHECK(s_uac_device->spk_service.callback_offered_bytes==1152);
    reset_fixture();prepare_speaker();speaker_fault=2;speaker_once();
    CHECK(speaker_after[0]==1&&speaker_calls==2);
    CHECK(s_uac_device->spk_service.backpressure_events==1);
    CHECK(fixture_spk_available==192); /* Third block remains in TinyUSB. */
    speaker_irq();speaker_once();
    CHECK(speaker_calls==3&&speaker_before[2]==3&&speaker_after[2]==3);
    CHECK(s_uac_device->spk_service.drained_bytes==1344);
    CHECK(s_uac_device->spk_service.callback_offered_bytes==1344);
    reset_fixture();prepare_speaker();speaker_fault=3;speaker_once();
    CHECK(speaker_calls==1&&speaker_after[0]==1);
    CHECK(s_uac_device->spk_service.cross_epoch_callback_bytes==960);
    reset_fixture();prepare_speaker();uac_device_notify_bus_event(UAC_DEVICE_BUS_UNMOUNTED);
    speaker_once();
    CHECK(speaker_calls==0&&s_uac_device->spk_service.discarded_epoch_bytes==960);
    reset_fixture();prepare_speaker();speaker_once();
    s_uac_device->spk_bytes_per_ms=sizeof(s_uac_device->spk_buf)/2u+1u;
    fixture_spk_available=(unsigned)s_uac_device->spk_bytes_per_ms;speaker_irq();
    CHECK(s_uac_device->spk_service.oversize_events==1);
    CHECK(fixture_spk_available==s_uac_device->spk_bytes_per_ms);
    CHECK(s_uac_device->spk_service.drained_bytes==s_uac_device->spk_service.callback_offered_bytes);
#else
    CHECK(speaker_after[0]==2&&speaker_calls==1); /* Retained overwrite/drop negative. */
    CHECK(s_uac_device->spk_data_size==0); /* Newly arrived block was erased. */
#endif
    printf("{\"adapter\":\"production-usb_device_uac.c\",\"epoch\":%d,\"demand\":%d,\"centered\":%d,\"hybrid\":%d,\"speaker_owned\":%d,\"prefill\":%d,\"assertions\":%u,\"status\":\"PASS-scoped-host\"}\n",WIDAC_UAC_MIC_EPOCH,WIDAC_UAC_MIC_DEMAND,WIDAC_UAC_MIC_CENTERED,WIDAC_UAC_MIC_HYBRID,WIDAC_UAC_SPK_HANDOFF,CONFIG_UAC_MIC_PREFILL_ON_START,test_count);
    free(s_uac_device);return 0;
}

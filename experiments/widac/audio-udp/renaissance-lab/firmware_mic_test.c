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
static void reset_fixture(void){
    if(s_uac_device){free(s_uac_device);s_uac_device=NULL;}
    fixture_fifo.used=0;fixture_fifo.depth=CFG_TUD_AUDIO_FUNC_1_EP_IN_SW_BUF_SZ;
    fixture_accepted_size=0;fixture_accept_limit=UINT32_MAX;fixture_no_fifo=false;fixture_on_write=NULL;
    fixture_notifications=0;fixture_lock_depth=0;fixture_isr=false;fixture_isr_notifications=0;fixture_task_api_in_isr=0;epoch=1;callback_calls=0;callback_fault=0;sample_byte=0;
    uac_device_config_t cfg={.skip_tinyusb_init=true,.input_cb=input,.input_epoch_cb=input_epoch,.spk_itf_num=1,.mic_itf_num=2};
    CHECK(uac_device_init(&cfg)==ESP_OK);
    tusb_control_request_t open={.wIndex=2,.wValue=1};
    CHECK(tud_audio_set_itf_cb(0,&open));
}
static void produce_once(void){
    fixture_running_task=true;fixture_task_waits=0;
    if(!setjmp(fixture_task_return))usb_mic_task(NULL);
    fixture_running_task=false;CHECK(fixture_lock_depth==0);
}
static void drain_endpoint(void){
    fixture_isr=true;
    CHECK(tud_audio_tx_done_isr(0,192,0,0x81,1));
    fixture_isr=false;
    CHECK(fixture_lock_depth==0);
#if WIDAC_UAC_MIC_EPOCH
    CHECK(fixture_task_api_in_isr==0);
#endif
}
int main(void){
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
    printf("{\"adapter\":\"production-usb_device_uac.c\",\"epoch\":%d,\"demand\":%d,\"centered\":%d,\"prefill\":%d,\"assertions\":%u,\"status\":\"PASS-scoped-host\"}\n",WIDAC_UAC_MIC_EPOCH,WIDAC_UAC_MIC_DEMAND,WIDAC_UAC_MIC_CENTERED,CONFIG_UAC_MIC_PREFILL_ON_START,test_count);
    free(s_uac_device);return 0;
}

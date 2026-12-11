#ifndef WIDAC_FIRMWARE_TEST_PLATFORM_H
#define WIDAC_FIRMWARE_TEST_PLATFORM_H
/* Host-only IDF/TinyUSB surface. Models controllable FIFO acceptance, not USB
 * timing, bus enumeration, interrupts, RF or the ESP32 scheduler. */
#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG -2
#define ESP_ERR_NO_MEM -3
#define ESP_RETURN_ON_FALSE(c,r,...) do {if (!(c)) return (r);} while (0)
static inline void fixture_log(const char *tag, ...) {(void)tag;}
#define ESP_LOGI(...) fixture_log(__VA_ARGS__)
#define ESP_LOGW(...) fixture_log(__VA_ARGS__)
#define ESP_LOGE(...) fixture_log(__VA_ARGS__)
#define ESP_LOGD(...) fixture_log(__VA_ARGS__)
#define TU_LOG1(...) fixture_log(__VA_ARGS__)
#define TU_LOG2(...) fixture_log(__VA_ARGS__)
#define TU_ASSERT(c) do {if (!(c)) return false;} while (0)
#define TU_VERIFY(c) TU_ASSERT(c)
#define TU_ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
#define tu_htole16(x) (x)
#define tu_htole32(x) (x)
#define tu_le16toh(x) (x)
#define tu_u16_low(x) ((uint8_t)(x))
#define CONFIG_USB_DEVICE_UAC_AS_PART 1
#define CONFIG_TINYUSB_RHPORT_HS 0
#ifndef CONFIG_UAC_MIC_PREFILL_ON_START
#define CONFIG_UAC_MIC_PREFILL_ON_START 1
#endif
#define DEFAULT_SAMPLE_RATE 48000u
#define CFG_TUD_AUDIO_FUNC_1_N_FORMATS 1
#define CFG_TUD_AUDIO_FUNC_1_FORMAT_1_RESOLUTION_RX 16
#define CFG_TUD_AUDIO_FUNC_1_FORMAT_1_RESOLUTION_TX 16
#define CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX 2
#define CFG_TUD_AUDIO_FUNC_1_FORMAT_1_N_BYTES_PER_SAMPLE_RX 2
#define CFG_TUD_AUDIO_FUNC_1_FORMAT_1_N_BYTES_PER_SAMPLE_TX 2
#define CFG_TUD_AUDIO_FUNC_1_EP_IN_SW_BUF_SZ 4312
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ 4312
#define SPEAK_CHANNEL_NUM 2
#define MIC_CHANNEL_NUM 2
#define MIC_INTERVAL_MS 10u
#define SPK_INTERVAL_MS 10u
#define CONFIG_UAC_SPK_NEW_PLAY_INTERVAL 100
#define CONFIG_UAC_TINYUSB_TASK_PRIORITY 5
#define CONFIG_UAC_TINYUSB_TASK_CORE 0
#define CONFIG_UAC_MIC_TASK_PRIORITY 5
#define CONFIG_UAC_MIC_TASK_CORE 0
#define CONFIG_UAC_SPK_TASK_PRIORITY 5
#define CONFIG_UAC_SPK_TASK_CORE 0
#define USB_DEVICE_UAC_VER_MAJOR 1
#define USB_DEVICE_UAC_VER_MINOR 3
#define USB_DEVICE_UAC_VER_PATCH 2
#define UAC2_ENTITY_CLOCK 1
#define UAC2_ENTITY_SPK_FEATURE_UNIT 2
#define AUDIO_CS_CTRL_SAM_FREQ 1
#define AUDIO_CS_REQ_CUR 1
#define AUDIO_CS_REQ_RANGE 2
#define AUDIO_CS_CTRL_CLK_VALID 2
#define AUDIO_FU_CTRL_MUTE 1
#define AUDIO_FU_CTRL_VOLUME 2
#define AUDIO_FEEDBACK_METHOD_FIFO_COUNT 1
#define USB_PHY_CTRL_OTG 0
#define USB_OTG_MODE_DEVICE 0
#define USB_PHY_TARGET_INT 0
#define USB_PHY_SPEED_HIGH 0
typedef void *usb_phy_handle_t;
typedef struct {int controller,otg_mode,target,otg_speed;} usb_phy_config_t;
static inline int usb_new_phy(const usb_phy_config_t *cfg, usb_phy_handle_t *out) {(void)cfg;*out=NULL;return 0;}
typedef struct {uint8_t bEntityID,bControlSelector,bRequest,bChannelNumber;uint16_t wLength,wIndex,wValue;} audio_control_request_t;
typedef audio_control_request_t tusb_control_request_t;
typedef struct {int32_t bCur;} audio_control_cur_4_t;
typedef struct {int16_t bCur;} audio_control_cur_2_t;
typedef struct {uint8_t bCur;} audio_control_cur_1_t;
#define audio_control_range_4_n_t(n) struct {uint16_t wNumSubRanges;struct {int32_t bMin,bMax,bRes;} subrange[n];}
#define audio_control_range_2_n_t(n) struct {uint16_t wNumSubRanges;struct {int16_t bMin,bMax,bRes;} subrange[n];}
typedef struct {int method;uint32_t sample_freq;} audio_feedback_params_t;
static inline bool tud_audio_buffer_and_schedule_control_xfer(uint8_t r,const tusb_control_request_t *q,const void *p,size_t n){(void)r;(void)q;(void)p;(void)n;return true;}
typedef unsigned TickType_t;
typedef int BaseType_t;
typedef void *TaskHandle_t;
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
static unsigned fixture_lock_depth;
#define portENTER_CRITICAL(m) do {(void)(m);++fixture_lock_depth;} while (0)
#define portEXIT_CRITICAL(m) do {(void)(m);assert(fixture_lock_depth);--fixture_lock_depth;} while (0)
#define pdPASS 1
#define pdTRUE 1
#define pdFALSE 0
#define pdFAIL 0
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(x) (x)
#define tskNO_AFFINITY -1
static bool fixture_isr;
static unsigned fixture_isr_notifications;
static unsigned fixture_task_api_in_isr;
static inline bool xPortInIsrContext(void){return fixture_isr;}
#define portENTER_CRITICAL_ISR(m) portENTER_CRITICAL(m)
#define portEXIT_CRITICAL_ISR(m) portEXIT_CRITICAL(m)
#define portYIELD_FROM_ISR() do {} while (0)
static unsigned fixture_notifications;
static unsigned fixture_task_waits;
static bool fixture_running_task;
static jmp_buf fixture_task_return;
static inline void xTaskNotifyGive(TaskHandle_t task) {(void)task;++fixture_notifications;if(fixture_isr)++fixture_task_api_in_isr;}
static inline void vTaskNotifyGiveFromISR(TaskHandle_t task,BaseType_t *woken){(void)task;assert(fixture_isr);++fixture_notifications;++fixture_isr_notifications;*woken=pdFALSE;}
static inline unsigned ulTaskNotifyTake(int clear, unsigned ticks) {(void)clear;(void)ticks;if (fixture_running_task && ++fixture_task_waits>1)longjmp(fixture_task_return,1);return 1;}
static inline TickType_t xTaskGetTickCount(void) {return 0;}
static inline void vTaskDelayUntil(TickType_t *t,TickType_t dt){*t+=dt;if(fixture_running_task)longjmp(fixture_task_return,1);}
static inline BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *),const char *name,unsigned stack,void *arg,unsigned priority,TaskHandle_t *handle,int core){(void)fn;(void)name;(void)stack;(void)arg;(void)priority;(void)core;if(handle)*handle=(void *)1;return pdPASS;}
static int64_t fixture_now_us = 1000000;
static inline int64_t esp_timer_get_time(void) {return fixture_now_us;}
static inline void tud_task(void) {}
static inline bool tusb_init(void) {return true;}
typedef struct {uint16_t used,depth;} tu_fifo_t;
static tu_fifo_t fixture_fifo={0,CFG_TUD_AUDIO_FUNC_1_EP_IN_SW_BUF_SZ};
static bool fixture_no_fifo;
static unsigned fixture_accept_limit=UINT32_MAX;
static uint8_t fixture_accepted[65536];
static size_t fixture_accepted_size;
static void (*fixture_on_write)(void);
static inline tu_fifo_t *tud_audio_n_get_ep_in_ff(uint8_t id){(void)id;return fixture_no_fifo?NULL:&fixture_fifo;}
static inline tu_fifo_t *tud_audio_get_ep_in_ff(void){return tud_audio_n_get_ep_in_ff(0);}
static inline uint16_t tu_fifo_remaining(tu_fifo_t *f){return f->depth-f->used;}
static inline uint16_t tu_fifo_depth(tu_fifo_t *f){return f->depth;}
static inline uint16_t tud_audio_n_write(uint8_t id,const void *data,uint16_t bytes){(void)id;if(fixture_on_write){void (*hook)(void)=fixture_on_write;fixture_on_write=NULL;hook();}uint16_t n=bytes;if(n>tu_fifo_remaining(&fixture_fifo))n=tu_fifo_remaining(&fixture_fifo);if(n>fixture_accept_limit)n=(uint16_t)fixture_accept_limit;assert(fixture_accepted_size+n<=sizeof(fixture_accepted));memcpy(fixture_accepted+fixture_accepted_size,data,n);fixture_accepted_size+=n;fixture_fifo.used+=n;return n;}
static inline uint16_t tud_audio_write(const void *data,uint16_t bytes){return tud_audio_n_write(0,data,bytes);}
static unsigned fixture_spk_available;
static uint8_t fixture_spk_byte;
static inline void tud_audio_n_clear_ep_out_ff(uint8_t id){(void)id;fixture_spk_available=0;}
static inline int tud_audio_n_available(uint8_t id){(void)id;return (int)fixture_spk_available;}
static inline int tud_audio_n_read(uint8_t id,void *dst,size_t n){(void)id;if(n>fixture_spk_available)n=fixture_spk_available;memset(dst,fixture_spk_byte,n);fixture_spk_available-=(unsigned)n;return (int)n;}
#endif

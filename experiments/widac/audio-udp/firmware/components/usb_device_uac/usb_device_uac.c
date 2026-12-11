/*
 * SPDX-FileCopyrightText: 2023-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_private/usb_phy.h"
#include "esp_timer.h"
#include "tusb.h"
#include "uac_config.h"
#include "usb_device_uac.h"
#include "uac_descriptors.h"

#ifndef WIDAC_UAC_SPK_HANDOFF
#define WIDAC_UAC_SPK_HANDOFF 0
#endif
#ifndef WIDAC_UAC_MIC_EPOCH
#define WIDAC_UAC_MIC_EPOCH 0
#endif
#ifndef WIDAC_UAC_MIC_DEMAND
#define WIDAC_UAC_MIC_DEMAND 0
#endif
#ifndef WIDAC_UAC_MIC_HYBRID
#define WIDAC_UAC_MIC_HYBRID 0
#endif
#if WIDAC_UAC_MIC_HYBRID && !WIDAC_UAC_MIC_DEMAND
#error Hybrid microphone service requires demand pacing
#endif
#ifndef WIDAC_UAC_MIC_CENTERED
#define WIDAC_UAC_MIC_CENTERED 0
#endif
#if WIDAC_UAC_MIC_HYBRID && !WIDAC_UAC_MIC_CENTERED
#error Hybrid microphone service requires the centered steady-state policy
#endif
#if WIDAC_UAC_MIC_CENTERED && !WIDAC_UAC_MIC_DEMAND
#error Centered microphone service requires demand pacing
#endif
#if WIDAC_UAC_MIC_DEMAND && !WIDAC_UAC_MIC_EPOCH
#error Demand microphone service requires epoch fencing
#endif

static const char *TAG = "usbd_uac";

const uint32_t sample_rates[] = {DEFAULT_SAMPLE_RATE};

#define N_SAMPLE_RATES  TU_ARRAY_SIZE(sample_rates)

enum {
    VOLUME_CTRL_0_DB = 0,
    VOLUME_CTRL_10_DB = 2560,
    VOLUME_CTRL_20_DB = 5120,
    VOLUME_CTRL_30_DB = 7680,
    VOLUME_CTRL_40_DB = 10240,
    VOLUME_CTRL_50_DB = 12800,
    VOLUME_CTRL_60_DB = 15360,
    VOLUME_CTRL_70_DB = 17920,
    VOLUME_CTRL_80_DB = 20480,
    VOLUME_CTRL_90_DB = 23040,
    VOLUME_CTRL_100_DB = 25600,
    VOLUME_CTRL_SILENCE = 0x8000,
};

// Resolution per format
const uint8_t spk_resolutions_per_format[CFG_TUD_AUDIO_FUNC_1_N_FORMATS] = {CFG_TUD_AUDIO_FUNC_1_FORMAT_1_RESOLUTION_RX};
const uint8_t mic_resolutions_per_format[CFG_TUD_AUDIO_FUNC_1_N_FORMATS] = {CFG_TUD_AUDIO_FUNC_1_FORMAT_1_RESOLUTION_TX};

typedef struct {
    usb_phy_handle_t phy_hdl;
    uac_device_config_t user_cfg;
    int8_t mute[CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX + 1];         // SPK feature unit (RX = OUT = SPK), +1 for master channel 0
    int16_t volume[CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX + 1];      // SPK feature unit (RX = OUT = SPK), +1 for master channel 0
    uint8_t mic_buf1[CFG_TUD_AUDIO_FUNC_1_EP_IN_SW_BUF_SZ];      // Buffer for microphone data
    uint8_t mic_buf2[CFG_TUD_AUDIO_FUNC_1_EP_IN_SW_BUF_SZ];      // Buffer for microphone data
    uint8_t spk_buf[CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ];      // Buffer for speaker data
    uint8_t *mic_buf_write;                                      // Pointer to the buffer to write to
    uint8_t *mic_buf_read;                                       // Pointer to the buffer to read from
    int spk_data_size;                                           // Speaker data size received in the last frame
    int mic_data_size;
    int spk_itf_num;
    int mic_itf_num;
    uint8_t spk_resolution;
    uint8_t mic_resolution;
    uint32_t current_sample_rate;                                // Current resolution, update on format change
    TaskHandle_t mic_task_handle;
    TaskHandle_t spk_task_handle;
    size_t spk_bytes_per_ms;
    size_t mic_bytes_per_ms;
    bool spk_active;
    bool mic_active;
    bool suspended;
    bool resume_spk_active;
    bool resume_mic_active;
#if WIDAC_UAC_MIC_EPOCH
    widac_mic_service_t mic_service;
#endif
#if WIDAC_UAC_MIC_HYBRID
    widac_mic_recovery_window_t mic_recovery;
#endif
#if WIDAC_UAC_SPK_HANDOFF
    widac_spk_service_t spk_service;
#endif
} uac_device_t;

static uac_device_t *s_uac_device = NULL;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
#if WIDAC_UAC_MIC_EPOCH || WIDAC_UAC_SPK_HANDOFF
#define UAC_ENTER_CRITICAL() do { if (xPortInIsrContext()) portENTER_CRITICAL_ISR(&s_mux); else portENTER_CRITICAL(&s_mux); } while (0)
#define UAC_EXIT_CRITICAL() do { if (xPortInIsrContext()) portEXIT_CRITICAL_ISR(&s_mux); else portEXIT_CRITICAL(&s_mux); } while (0)
#else
#define UAC_ENTER_CRITICAL()    portENTER_CRITICAL(&s_mux)
#define UAC_EXIT_CRITICAL()     portEXIT_CRITICAL(&s_mux)
#endif

static void notify_audio_task(TaskHandle_t handle)
{
#if WIDAC_UAC_MIC_EPOCH || WIDAC_UAC_SPK_HANDOFF
    /* Pinned TinyUSB audiod_xfer_isr is called directly from the DCD event
     * handler. Endpoint callbacks can therefore run in hardware IRQ context. */
    if (xPortInIsrContext()) {
        BaseType_t higher_priority_task_woken = pdFALSE;
        vTaskNotifyGiveFromISR(handle, &higher_priority_task_woken);
        if (higher_priority_task_woken) portYIELD_FROM_ISR();
        return;
    }
#endif
    xTaskNotifyGive(handle);
}

#if WIDAC_UAC_MIC_EPOCH
/* Caller holds s_mux while snapshotting recovery policy. */
static bool mic_centered_policy(void)
{
#if WIDAC_UAC_MIC_HYBRID
    return !widac_mic_recovery_window_boosted(&s_uac_device->mic_recovery,
        (uint64_t)esp_timer_get_time());
#else
    return WIDAC_UAC_MIC_CENTERED != 0;
#endif
}

static bool mic_can_produce(tu_fifo_t *fifo, size_t block_bytes, bool centered)
{
    if (fifo == NULL) return false;
    const size_t depth = tu_fifo_depth(fifo);
    const size_t used = depth - tu_fifo_remaining(fifo);
    return widac_mic_service_can_produce(depth, used, block_bytes,
        s_uac_device->mic_bytes_per_ms, centered);
}

static uint32_t mic_input_epoch(void)
{
    return s_uac_device->user_cfg.input_epoch_cb ?
        s_uac_device->user_cfg.input_epoch_cb(s_uac_device->user_cfg.cb_ctx) : 0;
}

/* Caller holds s_mux; application epoch getter is expressly lock-free. */
static void mic_refresh_epoch(void)
{
#if WIDAC_UAC_MIC_HYBRID
    const uint32_t before = s_uac_device->mic_service.generation;
#endif
    widac_mic_service_transition(&s_uac_device->mic_service,
        s_uac_device->mic_active, mic_input_epoch(), false);
#if WIDAC_UAC_MIC_HYBRID
    if (before != s_uac_device->mic_service.generation)
        widac_mic_recovery_window_reset(&s_uac_device->mic_recovery);
#endif
    s_uac_device->mic_data_size = (int)s_uac_device->mic_service.pending_bytes;
}

static void mic_set_active(bool active, bool force)
{
    UAC_ENTER_CRITICAL();
    s_uac_device->mic_active = active;
    widac_mic_service_transition(&s_uac_device->mic_service, active,
        mic_input_epoch(), force);
#if WIDAC_UAC_MIC_HYBRID
    widac_mic_recovery_window_reset(&s_uac_device->mic_recovery);
#endif
    s_uac_device->mic_data_size = 0;
    UAC_EXIT_CRITICAL();
}
#endif

bool uac_device_mic_service_snapshot(widac_mic_service_t *snapshot)
{
#if WIDAC_UAC_MIC_EPOCH
    if (!s_uac_device || !snapshot) return false;
    UAC_ENTER_CRITICAL();
    *snapshot = s_uac_device->mic_service;
    UAC_EXIT_CRITICAL();
    return true;
#else
    (void)snapshot;
    return false;
#endif
}

bool uac_device_mic_recovery_snapshot(widac_mic_recovery_window_t *snapshot)
{
#if WIDAC_UAC_MIC_HYBRID
    if (!s_uac_device || !snapshot) return false;
    UAC_ENTER_CRITICAL();
    *snapshot = s_uac_device->mic_recovery;
    UAC_EXIT_CRITICAL();
    return true;
#else
    (void)snapshot;
    return false;
#endif
}

#if WIDAC_UAC_SPK_HANDOFF
static void spk_set_active(bool active, bool force)
{
    UAC_ENTER_CRITICAL();
    s_uac_device->spk_active = active;
    widac_spk_service_transition(&s_uac_device->spk_service, active, force);
    UAC_EXIT_CRITICAL();
}
#endif

bool uac_device_spk_service_snapshot(widac_spk_service_t *snapshot)
{
#if WIDAC_UAC_SPK_HANDOFF
    if (!s_uac_device || !snapshot) return false;
    UAC_ENTER_CRITICAL();
    *snapshot = s_uac_device->spk_service;
    UAC_EXIT_CRITICAL();
    return true;
#else
    (void)snapshot;
    return false;
#endif
}

static void notify_stream_state(uac_stream_direction_t direction, bool active)
{
    if (s_uac_device != NULL && s_uac_device->user_cfg.stream_state_cb != NULL) {
        s_uac_device->user_cfg.stream_state_cb(direction, active, s_uac_device->user_cfg.cb_ctx);
    }
}

void uac_device_notify_bus_event(uac_device_bus_event_t event)
{
    if (s_uac_device == NULL) {
        return;
    }

    switch (event) {
    case UAC_DEVICE_BUS_MOUNTED:
    case UAC_DEVICE_BUS_UNMOUNTED:
        s_uac_device->suspended = false;
        s_uac_device->resume_spk_active = false;
        s_uac_device->resume_mic_active = false;
#if WIDAC_UAC_SPK_HANDOFF
        spk_set_active(false, true);
#else
        s_uac_device->spk_active = false;
#endif
#if WIDAC_UAC_MIC_EPOCH
        mic_set_active(false, true);
#else
        s_uac_device->mic_active = false;
#endif
        notify_stream_state(UAC_STREAM_PLAYBACK, false);
        notify_stream_state(UAC_STREAM_CAPTURE, false);
        ESP_LOGI(TAG, "USB %s", event == UAC_DEVICE_BUS_MOUNTED ? "mounted" : "unmounted");
        break;
    case UAC_DEVICE_BUS_SUSPENDED:
        if (!s_uac_device->suspended) {
            s_uac_device->resume_spk_active = s_uac_device->spk_active;
            s_uac_device->resume_mic_active = s_uac_device->mic_active;
#if WIDAC_UAC_SPK_HANDOFF
        spk_set_active(false, true);
#else
        s_uac_device->spk_active = false;
#endif
#if WIDAC_UAC_MIC_EPOCH
        mic_set_active(false, true);
#else
        s_uac_device->mic_active = false;
#endif
            s_uac_device->suspended = true;
            notify_stream_state(UAC_STREAM_PLAYBACK, false);
            notify_stream_state(UAC_STREAM_CAPTURE, false);
            ESP_LOGI(TAG, "USB suspended");
        }
        break;
    case UAC_DEVICE_BUS_RESUMED:
        if (s_uac_device->suspended) {
            s_uac_device->suspended = false;
#if WIDAC_UAC_SPK_HANDOFF
        spk_set_active(s_uac_device->resume_spk_active, true);
#else
        s_uac_device->spk_active = s_uac_device->resume_spk_active;
#endif
#if WIDAC_UAC_MIC_EPOCH
            mic_set_active(s_uac_device->resume_mic_active, true);
#else
            s_uac_device->mic_active = s_uac_device->resume_mic_active;
#endif
            s_uac_device->resume_spk_active = false;
            s_uac_device->resume_mic_active = false;
            if (s_uac_device->spk_active) {
                notify_stream_state(UAC_STREAM_PLAYBACK, true);
                notify_audio_task(s_uac_device->spk_task_handle);
            }
            if (s_uac_device->mic_active) {
                notify_stream_state(UAC_STREAM_CAPTURE, true);
                notify_audio_task(s_uac_device->mic_task_handle);
            }
            ESP_LOGI(TAG, "USB resumed");
        }
        break;
    default:
        ESP_LOGW(TAG, "Unknown USB bus event: %d", (int)event);
        break;
    }
}

static void usb_phy_init(void)
{
    // Configure USB PHY
    usb_phy_config_t phy_conf = {
        .controller = USB_PHY_CTRL_OTG,
        .otg_mode = USB_OTG_MODE_DEVICE,
        .target = USB_PHY_TARGET_INT,
#if CONFIG_TINYUSB_RHPORT_HS
        .otg_speed = USB_PHY_SPEED_HIGH,
#endif
    };
    usb_new_phy(&phy_conf, &s_uac_device->phy_hdl);
}

static void tusb_device_task(void *arg)
{
    while (1) {
        tud_task();
    }
}

#if !CONFIG_USB_DEVICE_UAC_AS_PART
// Invoked when device is mounted
void tud_mount_cb(void)
{
    uac_device_notify_bus_event(UAC_DEVICE_BUS_MOUNTED);
}

// Invoked when device is unmounted
void tud_umount_cb(void)
{
    uac_device_notify_bus_event(UAC_DEVICE_BUS_UNMOUNTED);
}

// Invoked when usb bus is suspended
// remote_wakeup_en : if host allow us to perform remote wakeup
// Within 7ms, device must draw an average of current less than 2.5 mA from bus
void tud_suspend_cb(bool remote_wakeup_en)
{
    (void)remote_wakeup_en;
    uac_device_notify_bus_event(UAC_DEVICE_BUS_SUSPENDED);
}

// Invoked when usb bus is resumed
void tud_resume_cb(void)
{
    uac_device_notify_bus_event(UAC_DEVICE_BUS_RESUMED);
}
#endif

// Helper for clock get requests
static bool tud_audio_clock_get_request(uint8_t rhport, audio_control_request_t const *request)
{
    TU_ASSERT(request->bEntityID == UAC2_ENTITY_CLOCK);

    if (request->bControlSelector == AUDIO_CS_CTRL_SAM_FREQ) {
        if (request->bRequest == AUDIO_CS_REQ_CUR) {
            TU_LOG1("Clock get current freq %lu\r\n", s_uac_device->current_sample_rate);
            audio_control_cur_4_t curf = { (int32_t) tu_htole32(s_uac_device->current_sample_rate) };
            return tud_audio_buffer_and_schedule_control_xfer(rhport, (tusb_control_request_t const *)request, &curf, sizeof(curf));
        } else if (request->bRequest == AUDIO_CS_REQ_RANGE) {
            audio_control_range_4_n_t(N_SAMPLE_RATES) rangef = {
                .wNumSubRanges = tu_htole16(N_SAMPLE_RATES)
            };
            TU_LOG1("Clock get %d freq ranges\r\n", N_SAMPLE_RATES);
            for (uint8_t i = 0; i < N_SAMPLE_RATES; i++) {
                rangef.subrange[i].bMin = (int32_t) sample_rates[i];
                rangef.subrange[i].bMax = (int32_t) sample_rates[i];
                rangef.subrange[i].bRes = 0;
                TU_LOG1("Range %d (%d, %d, %d)\r\n", i, (int)rangef.subrange[i].bMin, (int)rangef.subrange[i].bMax, (int)rangef.subrange[i].bRes);
            }

            return tud_audio_buffer_and_schedule_control_xfer(rhport, (tusb_control_request_t const *)request, &rangef, sizeof(rangef));
        }
    } else if (request->bControlSelector == AUDIO_CS_CTRL_CLK_VALID && request->bRequest == AUDIO_CS_REQ_CUR) {
        audio_control_cur_1_t cur_valid = {
            .bCur = 1
        };
        TU_LOG1("Clock get is valid %u\r\n", cur_valid.bCur);
        return tud_audio_buffer_and_schedule_control_xfer(rhport, (tusb_control_request_t const *)request, &cur_valid, sizeof(cur_valid));
    }

    TU_LOG1("Clock get request not supported, entity = %u, selector = %u, request = %u\r\n", request->bEntityID, request->bControlSelector, request->bRequest);
    return false;
}

// Helper for clock set requests
static bool tud_audio_clock_set_request(uint8_t rhport, audio_control_request_t const *request, uint8_t const *buf)
{
    (void)rhport;

    TU_ASSERT(request->bEntityID == UAC2_ENTITY_CLOCK);
    TU_VERIFY(request->bRequest == AUDIO_CS_REQ_CUR);

    if (request->bControlSelector == AUDIO_CS_CTRL_SAM_FREQ) {
        TU_VERIFY(request->wLength == sizeof(audio_control_cur_4_t));

        uint32_t target_sample_rate = (uint32_t)((audio_control_cur_4_t const *)buf)->bCur;
        TU_LOG1("Clock set current freq: %ld\r\n", target_sample_rate);

        if (target_sample_rate != s_uac_device->current_sample_rate) {
            // For now, we only support one sample rate
            return false;
        }

        return true;
    } else {
        TU_LOG1("Clock set request not supported, entity = %u, selector = %u, request = %u\r\n",
                request->bEntityID, request->bControlSelector, request->bRequest);
        return false;
    }
}

void tud_audio_feedback_params_cb(uint8_t func_id, uint8_t alt_itf, audio_feedback_params_t* feedback_param)
{
    (void)func_id;
    (void)alt_itf;
    // Set feedback method to fifo counting
    feedback_param->method = AUDIO_FEEDBACK_METHOD_FIFO_COUNT;
    feedback_param->sample_freq = s_uac_device->current_sample_rate;

    ESP_LOGD(TAG, "Feedback method: %d, sample freq: %"PRIu32"", feedback_param->method, feedback_param->sample_freq);
}

// Helper for feature unit get requests
static bool tud_audio_feature_unit_get_request(uint8_t rhport, audio_control_request_t const *request)
{
    TU_ASSERT(request->bEntityID == UAC2_ENTITY_SPK_FEATURE_UNIT);

    if (request->bControlSelector == AUDIO_FU_CTRL_MUTE && request->bRequest == AUDIO_CS_REQ_CUR) {
        audio_control_cur_1_t mute1 = {
            .bCur = s_uac_device->mute[request->bChannelNumber]
        };
        TU_LOG1("Get channel %u mute %d\r\n", request->bChannelNumber, mute1.bCur);
        return tud_audio_buffer_and_schedule_control_xfer(rhport, (tusb_control_request_t const *)request, &mute1, sizeof(mute1));
    } else if (UAC2_ENTITY_SPK_FEATURE_UNIT && request->bControlSelector == AUDIO_FU_CTRL_VOLUME) {
        if (request->bRequest == AUDIO_CS_REQ_RANGE) {
            audio_control_range_2_n_t(1) range_vol = {
                .wNumSubRanges = tu_htole16(1),
                .subrange[0] = { .bMin = tu_htole16(-VOLUME_CTRL_50_DB), tu_htole16(VOLUME_CTRL_0_DB), tu_htole16(256) }
            };
            TU_LOG1("Get channel %u volume range (%d, %d, %u) dB\r\n", request->bChannelNumber,
                    range_vol.subrange[0].bMin / 256, range_vol.subrange[0].bMax / 256, range_vol.subrange[0].bRes / 256);
            return tud_audio_buffer_and_schedule_control_xfer(rhport, (tusb_control_request_t const *)request, &range_vol, sizeof(range_vol));
        } else if (request->bRequest == AUDIO_CS_REQ_CUR) {
            audio_control_cur_2_t cur_vol = {
                .bCur = tu_htole16(s_uac_device->volume[request->bChannelNumber])
            };
            TU_LOG1("Get channel %u volume %d dB\r\n", request->bChannelNumber, cur_vol.bCur / 256);
            return tud_audio_buffer_and_schedule_control_xfer(rhport, (tusb_control_request_t const *)request, &cur_vol, sizeof(cur_vol));
        }
    }
    TU_LOG1("Feature unit get request not supported, entity = %u, selector = %u, request = %u\r\n",
            request->bEntityID, request->bControlSelector, request->bRequest);

    return false;
}

static bool tud_audio_feature_unit_set_request(uint8_t rhport, audio_control_request_t const *request, uint8_t const *buf)
{
    (void)rhport;

    TU_ASSERT(request->bEntityID == UAC2_ENTITY_SPK_FEATURE_UNIT);
    TU_VERIFY(request->bRequest == AUDIO_CS_REQ_CUR);

    if (request->bControlSelector == AUDIO_FU_CTRL_MUTE) {
        TU_VERIFY(request->wLength == sizeof(audio_control_cur_1_t));
        s_uac_device->mute[request->bChannelNumber] = ((audio_control_cur_1_t const *)buf)->bCur;
        TU_LOG1("Set speaker channel %d Mute: %d\r\n", request->bChannelNumber, s_uac_device->mute[request->bChannelNumber]);
        if (s_uac_device->user_cfg.set_mute_cb) {
            s_uac_device->user_cfg.set_mute_cb(s_uac_device->mute[request->bChannelNumber], s_uac_device->user_cfg.cb_ctx);
        }

        return true;
    } else if (request->bControlSelector == AUDIO_FU_CTRL_VOLUME) {
        TU_VERIFY(request->wLength == sizeof(audio_control_cur_2_t));
        s_uac_device->volume[request->bChannelNumber] = ((audio_control_cur_2_t const *)buf)->bCur;
        int volume_db = s_uac_device->volume[request->bChannelNumber] / 256; // Convert to dB
        int volume = (volume_db + 50) * 2; // Map to range 0 to 100
        TU_LOG1("Set speaker channel %d volume: %d dB (%d)\r\n", request->bChannelNumber, volume_db, volume);
        if (s_uac_device->user_cfg.set_volume_cb) {
            s_uac_device->user_cfg.set_volume_cb(volume, s_uac_device->user_cfg.cb_ctx);
        }
        return true;
    } else {
        TU_LOG1("Feature unit set request not supported, entity = %u, selector = %u, request = %u\r\n",
                request->bEntityID, request->bControlSelector, request->bRequest);
        return false;
    }
}

//--------------------------------------------------------------------+
// Application Callback API Implementations
//--------------------------------------------------------------------+

// Invoked when audio class specific get request received for an entity
bool tud_audio_get_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p_request)
{
    audio_control_request_t const *request = (audio_control_request_t const *)p_request;

    if (request->bEntityID == UAC2_ENTITY_CLOCK) {
        return tud_audio_clock_get_request(rhport, request);
    }
    if (request->bEntityID == UAC2_ENTITY_SPK_FEATURE_UNIT) {
        return tud_audio_feature_unit_get_request(rhport, request);
    } else {
        TU_LOG1("Get request not handled, entity = %d, selector = %d, request = %d\r\n",
                request->bEntityID, request->bControlSelector, request->bRequest);
    }
    return false;
}

// Invoked when audio class specific set request received for an entity
bool tud_audio_set_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p_request, uint8_t *buf)
{
    audio_control_request_t const *request = (audio_control_request_t const *)p_request;

    if (request->bEntityID == UAC2_ENTITY_SPK_FEATURE_UNIT) {
        return tud_audio_feature_unit_set_request(rhport, request, buf);
    }
    if (request->bEntityID == UAC2_ENTITY_CLOCK) {
        return tud_audio_clock_set_request(rhport, request, buf);
    }
    TU_LOG1("Set request not handled, entity = %d, selector = %d, request = %d\r\n",
            request->bEntityID, request->bControlSelector, request->bRequest);

    return false;
}

bool tud_audio_set_itf_close_EP_cb(uint8_t rhport, tusb_control_request_t const *p_request)
{
    (void)rhport;

    uint8_t const itf = tu_u16_low(tu_le16toh(p_request->wIndex));
    uint8_t const alt = tu_u16_low(tu_le16toh(p_request->wValue));

#if SPEAK_CHANNEL_NUM
    if (s_uac_device->spk_itf_num == itf && alt == 0) {
        TU_LOG2("Speaker interface closed");
        s_uac_device->spk_data_size = 0;
#if WIDAC_UAC_SPK_HANDOFF
        spk_set_active(false, true);
#else
        s_uac_device->spk_active = false;
#endif
        s_uac_device->resume_spk_active = false;
        notify_stream_state(UAC_STREAM_PLAYBACK, false);
    }
#endif

#if MIC_CHANNEL_NUM
    if (s_uac_device->mic_itf_num == itf && alt == 0) {
        TU_LOG2("Microphone interface closed");
        s_uac_device->mic_data_size = 0;
#if WIDAC_UAC_MIC_EPOCH
        mic_set_active(false, true);
#else
        s_uac_device->mic_active = false;
#endif
        s_uac_device->resume_mic_active = false;
        notify_stream_state(UAC_STREAM_CAPTURE, false);
    }
#endif

    return true;
}

bool tud_audio_set_itf_cb(uint8_t rhport, tusb_control_request_t const *p_request)
{
    (void)rhport;
    uint8_t const itf = tu_u16_low(tu_le16toh(p_request->wIndex));
    uint8_t const alt = tu_u16_low(tu_le16toh(p_request->wValue));

    TU_LOG2("Set interface %d alt %d\r\n", itf, alt);

#if SPEAK_CHANNEL_NUM
    if (s_uac_device->spk_itf_num == itf && alt != 0) {
        s_uac_device->spk_data_size = 0;
#if WIDAC_UAC_SPK_HANDOFF
        UAC_ENTER_CRITICAL();
#endif
        s_uac_device->spk_resolution = spk_resolutions_per_format[alt - 1];
#if WIDAC_UAC_SPK_HANDOFF
        s_uac_device->spk_bytes_per_ms = s_uac_device->current_sample_rate / 1000 * SPEAK_CHANNEL_NUM * CFG_TUD_AUDIO_FUNC_1_FORMAT_1_N_BYTES_PER_SAMPLE_RX;
        UAC_EXIT_CRITICAL();
#endif
#if WIDAC_UAC_SPK_HANDOFF
        spk_set_active(true, true);
#else
        s_uac_device->spk_active = true;
#endif
        s_uac_device->resume_spk_active = true;
        notify_stream_state(UAC_STREAM_PLAYBACK, true);
#if !WIDAC_UAC_SPK_HANDOFF
        s_uac_device->spk_bytes_per_ms = s_uac_device->current_sample_rate / 1000 * SPEAK_CHANNEL_NUM * CFG_TUD_AUDIO_FUNC_1_FORMAT_1_N_BYTES_PER_SAMPLE_RX;
#endif
        notify_audio_task(s_uac_device->spk_task_handle);
        TU_LOG1("Speaker interface %d-%d opened", itf, alt);
        printf("Speaker interface %d-%d opened\n", itf, alt);
    }
#endif

#if MIC_CHANNEL_NUM
    if (s_uac_device->mic_itf_num == itf && alt != 0) {
        s_uac_device->mic_data_size = 0;
#if WIDAC_UAC_MIC_EPOCH
        UAC_ENTER_CRITICAL();
#endif
        s_uac_device->mic_resolution = mic_resolutions_per_format[alt - 1];
#if WIDAC_UAC_MIC_EPOCH
        s_uac_device->mic_bytes_per_ms = s_uac_device->current_sample_rate / 1000 * MIC_CHANNEL_NUM * CFG_TUD_AUDIO_FUNC_1_FORMAT_1_N_BYTES_PER_SAMPLE_TX;
        UAC_EXIT_CRITICAL();
#endif
#if WIDAC_UAC_MIC_EPOCH
        mic_set_active(true, true);
#else
        s_uac_device->mic_active = true;
#endif
        s_uac_device->resume_mic_active = true;
        notify_stream_state(UAC_STREAM_CAPTURE, true);
#if !WIDAC_UAC_MIC_EPOCH
        s_uac_device->mic_bytes_per_ms = s_uac_device->current_sample_rate / 1000 * MIC_CHANNEL_NUM * CFG_TUD_AUDIO_FUNC_1_FORMAT_1_N_BYTES_PER_SAMPLE_TX;
#endif
#if CONFIG_UAC_MIC_PREFILL_ON_START
        // Prefill to the flow-control setpoint (depth/2): the controller only
        // corrects ~0.4% per packet, so from an empty FIFO it climbs for
        // seconds, sending audible zero-length packets on the way. Mirrors
        // the speaker path's buffered start.
        tu_fifo_t *in_ff = tud_audio_get_ep_in_ff();
        if (in_ff != NULL) {
            static const uint8_t zeros[64] = {0};
            uint16_t want = tu_fifo_depth(in_ff) / 2;
            while (want > 0) {
                uint16_t chunk = (want > sizeof(zeros)) ? (uint16_t)sizeof(zeros) : want;
                if (tud_audio_write(zeros, chunk) != chunk) {
                    break;
                }
                want -= chunk;
            }
        }
#endif
        notify_audio_task(s_uac_device->mic_task_handle);
        TU_LOG1("Microphone interface %d-%d opened", itf, alt);
        printf("Microphone interface %d-%d opened\n", itf, alt);
    }
#endif

    return true;
}

bool tud_audio_rx_done_isr(uint8_t rhport, uint16_t n_bytes_received, uint8_t func_id, uint8_t ep_out, uint8_t cur_alt_setting)
{
    (void)rhport;
    (void)ep_out;
    (void)cur_alt_setting;

    static bool new_play = false;
    static int64_t last_time = 0;
    int64_t now = esp_timer_get_time();

    /**
     * @brief If no data is received for a certain period, it is considered as the initiation
     *        of a new audio transmission. At this point, the FIFO data is cleared, and a segment
     *        of data is buffered in the I2S.
     */
    if (now - last_time > 100 * CONFIG_UAC_SPK_NEW_PLAY_INTERVAL) {
        new_play = true;
        tud_audio_n_clear_ep_out_ff(func_id);
    }
    last_time = now;

    int bytes_remained = tud_audio_n_available(func_id);

    size_t bytes_require = s_uac_device->spk_bytes_per_ms;

    if (new_play) {
        /*!< Buffer a segment of data in the I2S and control the data size to be half of the UAC FIFO size. */
        bytes_require = SPK_INTERVAL_MS * s_uac_device->spk_bytes_per_ms / 2;
        if (bytes_remained < bytes_require) {
            return true;
        }
        new_play = false;
    }

#if WIDAC_UAC_SPK_HANDOFF
    UAC_ENTER_CRITICAL();
    const size_t slot_capacity = sizeof(s_uac_device->spk_buf) / 2u;
    const int slot = widac_spk_service_free_slot(&s_uac_device->spk_service);
    if (bytes_require > slot_capacity) {
        ++s_uac_device->spk_service.oversize_events;
    } else if (slot >= 0) {
        const uint32_t received = tud_audio_n_read(func_id,
            s_uac_device->spk_buf + (size_t)slot * slot_capacity, bytes_require);
        widac_spk_service_publish(&s_uac_device->spk_service, (unsigned)slot, received);
    }
    UAC_EXIT_CRITICAL();
    /* A full pair leaves bytes in TinyUSB's FIFO; it does not overwrite the
     * callback's slot. FIFO overflow remains a distinct physical observation. */
#else
    s_uac_device->spk_data_size = tud_audio_n_read(func_id, s_uac_device->spk_buf, bytes_require);
#endif
    notify_audio_task(s_uac_device->spk_task_handle);
    return true;
}

bool tud_audio_tx_done_isr(uint8_t rhport, uint16_t n_bytes_sent, uint8_t func_id, uint8_t ep_in, uint8_t cur_alt_setting)
{
    (void)rhport;
    (void)n_bytes_sent;
    (void)ep_in;
    (void)cur_alt_setting;
    size_t bytes_require = MIC_INTERVAL_MS * s_uac_device->mic_bytes_per_ms;
    tu_fifo_t *sw_in_fifo = tud_audio_n_get_ep_in_ff(func_id);
    if (sw_in_fifo == NULL) return true;
#if WIDAC_UAC_MIC_EPOCH
    /* TinyUSB can call this from DWC2 interrupt context. The handoff uses
     * context-correct critical sections and task notification APIs; no DSP,
     * application input callback, blocking lock or allocation runs here.
     * Keep pending suffixes until actual FIFO acceptance in demand mode. */
    UAC_ENTER_CRITICAL();
    mic_refresh_epoch();
    if (s_uac_device->mic_service.active &&
        s_uac_device->mic_service.pending_bytes != 0 &&
        (WIDAC_UAC_MIC_DEMAND || tu_fifo_remaining(sw_in_fifo) >= bytes_require)) {
        const uint32_t enqueue_epoch = s_uac_device->mic_service.input_epoch;
        size_t accepted = tud_audio_n_write(func_id,
            s_uac_device->mic_buf_read + s_uac_device->mic_service.pending_offset,
            s_uac_device->mic_service.pending_bytes);
        widac_mic_service_written(&s_uac_device->mic_service, accepted,
            WIDAC_UAC_MIC_DEMAND != 0);
        const uint32_t after_enqueue_epoch = mic_input_epoch();
        if (after_enqueue_epoch != enqueue_epoch) {
            /* The source epoch is owned on another core. Detect a transition
             * during FIFO copying; accepted bytes cannot be claimed retracted. */
            s_uac_device->mic_service.cross_epoch_queued_bytes += (uint32_t)accepted;
            widac_mic_service_transition(&s_uac_device->mic_service,
                s_uac_device->mic_active, after_enqueue_epoch, false);
#if WIDAC_UAC_MIC_HYBRID
            widac_mic_recovery_window_reset(&s_uac_device->mic_recovery);
#endif
        }
        s_uac_device->mic_data_size = (int)s_uac_device->mic_service.pending_bytes;
    }
#if WIDAC_UAC_MIC_HYBRID
    /* Observe an actual unmet producer need while endpoint callbacks continue.
     * A skipped DWC2 callback alone is not proof of microphone-task starvation. */
    const bool needs_block = s_uac_device->mic_service.active &&
        s_uac_device->mic_service.pending_bytes == 0 &&
        mic_can_produce(sw_in_fifo, bytes_require, true);
    widac_mic_recovery_window_note_need(&s_uac_device->mic_recovery,
        (uint64_t)esp_timer_get_time(), needs_block);
#endif
    const bool request = s_uac_device->mic_service.active &&
        s_uac_device->mic_service.pending_bytes == 0 &&
        mic_can_produce(sw_in_fifo, bytes_require, mic_centered_policy());
    UAC_EXIT_CRITICAL();
#if WIDAC_UAC_MIC_DEMAND
    if (request) notify_audio_task(s_uac_device->mic_task_handle);
#else
    (void)request;
#endif
#else
    uint16_t fifo_remained = tu_fifo_remaining(sw_in_fifo);
    if (fifo_remained < bytes_require) return true;
    UAC_ENTER_CRITICAL();
    if (s_uac_device->mic_data_size > 0) {
        tud_audio_n_write(func_id, (void *)s_uac_device->mic_buf_read, s_uac_device->mic_data_size);
        s_uac_device->mic_data_size = 0;
    }
    UAC_EXIT_CRITICAL();
#endif
    return true;
}

#if SPEAK_CHANNEL_NUM
static void usb_spk_task(void *pvParam)
{
#if WIDAC_UAC_SPK_HANDOFF
    (void)pvParam;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        /* At most two owned blocks per wake; callbacks and DSP stay in task
         * context, and the ISR cannot mutate a READING slot. */
        for (unsigned serviced = 0; serviced < 2; ++serviced) {
            UAC_ENTER_CRITICAL();
            const int slot = widac_spk_service_claim(&s_uac_device->spk_service);
            const uint32_t bytes = slot >= 0 ? s_uac_device->spk_service.bytes[slot] : 0;
            UAC_EXIT_CRITICAL();
            if (slot < 0) break;
            const size_t slot_capacity = sizeof(s_uac_device->spk_buf) / 2u;
            const esp_err_t result = s_uac_device->user_cfg.output_cb ?
                s_uac_device->user_cfg.output_cb(s_uac_device->spk_buf +
                    (size_t)slot * slot_capacity, bytes, s_uac_device->user_cfg.cb_ctx) : ESP_FAIL;
            UAC_ENTER_CRITICAL();
            widac_spk_service_complete(&s_uac_device->spk_service,
                (unsigned)slot, result == ESP_OK);
            UAC_EXIT_CRITICAL();
        }
    }
#else
    while (1) {
        if (s_uac_device->spk_active == false) {
            ulTaskNotifyTake(pdFAIL, portMAX_DELAY);
            continue;
        }
        // clear the notification
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (s_uac_device->spk_data_size == 0) {
            continue;
        }
        // playback the data from the ring buffer chunk by chunk
        if (s_uac_device->user_cfg.output_cb) {
            s_uac_device->user_cfg.output_cb((uint8_t *)s_uac_device->spk_buf, s_uac_device->spk_data_size, s_uac_device->user_cfg.cb_ctx);
        }
        s_uac_device->spk_data_size = 0;
    }
#endif
}
#endif

#if MIC_CHANNEL_NUM
#if WIDAC_UAC_MIC_EPOCH
/* One production opportunity, split out so the exact adapter is tested with a
 * stub endpoint and an adversarial callback. Never called in interrupt context. */
static void usb_mic_service_once(void)
{
    UAC_ENTER_CRITICAL();
    mic_refresh_epoch();
    const bool active = s_uac_device->mic_service.active;
    const bool pending = s_uac_device->mic_service.pending_bytes != 0;
    const widac_mic_ticket_t ticket = widac_mic_service_ticket(&s_uac_device->mic_service);
    const size_t bytes_require = MIC_INTERVAL_MS * s_uac_device->mic_bytes_per_ms;
    uint8_t *const write_buffer = s_uac_device->mic_buf_write;
#if WIDAC_UAC_MIC_DEMAND
    const bool centered = mic_centered_policy();
#endif
    UAC_EXIT_CRITICAL();
    if (!active || bytes_require == 0 || bytes_require > sizeof(s_uac_device->mic_buf1) ||
        (WIDAC_UAC_MIC_DEMAND && pending)) return;
#if WIDAC_UAC_MIC_DEMAND
    tu_fifo_t *fifo = tud_audio_get_ep_in_ff();
    if (!mic_can_produce(fifo, bytes_require, centered)) return;
#endif
    if (s_uac_device->user_cfg.input_cb) {
        size_t bytes_read = 0;
        const esp_err_t ret = s_uac_device->user_cfg.input_cb(write_buffer,
            bytes_require, &bytes_read, s_uac_device->user_cfg.cb_ctx);
        UAC_ENTER_CRITICAL();
        mic_refresh_epoch();
        if (ret == ESP_OK && widac_mic_service_publish(&s_uac_device->mic_service,
            ticket, bytes_read, bytes_require, WIDAC_UAC_MIC_DEMAND != 0)) {
            s_uac_device->mic_buf_write = s_uac_device->mic_buf_read;
            s_uac_device->mic_buf_read = write_buffer;
            s_uac_device->mic_data_size = (int)bytes_read;
        } else if (ret != ESP_OK) {
            ++s_uac_device->mic_service.callback_errors;
        }
        UAC_EXIT_CRITICAL();
    }
}
#endif

static void usb_mic_task(void *pvParam)
{
    (void)pvParam;
#if WIDAC_UAC_MIC_EPOCH
#if WIDAC_UAC_MIC_DEMAND
    for (;;) {
        /* Both start and endpoint drain wake this task. A full endpoint and an
         * outstanding block cannot advance the source clock or overwrite PCM. */
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        usb_mic_service_once();
    }
#else
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        UAC_ENTER_CRITICAL();
        const bool active = s_uac_device->mic_active;
        UAC_EXIT_CRITICAL();
        if (!active) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            wake = xTaskGetTickCount();
            continue;
        }
        usb_mic_service_once();
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(MIC_INTERVAL_MS));
    }
#endif
#else
    TickType_t xLastWakeTime = xTaskGetTickCount();
    while (1) {
        if (s_uac_device->mic_active == false) {
            // clear the notification
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            xLastWakeTime = xTaskGetTickCount();
            continue;
        }
        // clear the notification
        // read data from the microphone chunk by chunk
        size_t bytes_require = MIC_INTERVAL_MS * s_uac_device->mic_bytes_per_ms;
        if (s_uac_device->user_cfg.input_cb) {
            size_t bytes_read = 0;
            esp_err_t ret = s_uac_device->user_cfg.input_cb((uint8_t *)s_uac_device->mic_buf_write, bytes_require, &bytes_read, s_uac_device->user_cfg.cb_ctx);
            if (ret != ESP_OK) {
                ESP_LOGE(TAG, "Failed to read data from mic");
                continue;
            }
            uint8_t *tmp_buf = s_uac_device->mic_buf_write;
            UAC_ENTER_CRITICAL();
            s_uac_device->mic_buf_write = s_uac_device->mic_buf_read;
            s_uac_device->mic_buf_read = tmp_buf;
            s_uac_device->mic_data_size = bytes_read;
            UAC_EXIT_CRITICAL();
        }

        vTaskDelayUntil(&xLastWakeTime, pdMS_TO_TICKS(MIC_INTERVAL_MS));
    }
#endif
}
#endif

esp_err_t uac_device_init(uac_device_config_t *config)
{
    ESP_RETURN_ON_FALSE(config != NULL, ESP_ERR_INVALID_ARG, TAG, "config is NULL");
    if (s_uac_device != NULL) {
        ESP_LOGW(TAG, "uac device already initialized");
        return ESP_OK;
    }
    s_uac_device = calloc(1, sizeof(uac_device_t));
    ESP_RETURN_ON_FALSE(s_uac_device != NULL, ESP_ERR_NO_MEM, TAG, "Failed to allocate memory for uac device");
    s_uac_device->user_cfg.output_cb = config->output_cb;
    s_uac_device->user_cfg.input_cb = config->input_cb;
    s_uac_device->user_cfg.cb_ctx = config->cb_ctx;
    s_uac_device->user_cfg.set_mute_cb = config->set_mute_cb;
    s_uac_device->user_cfg.set_volume_cb = config->set_volume_cb;
    s_uac_device->user_cfg.stream_state_cb = config->stream_state_cb;
    s_uac_device->user_cfg.input_epoch_cb = config->input_epoch_cb;
    s_uac_device->current_sample_rate = DEFAULT_SAMPLE_RATE;
    s_uac_device->mic_buf_write = s_uac_device->mic_buf1;
    s_uac_device->mic_buf_read = s_uac_device->mic_buf2;

#if CONFIG_USB_DEVICE_UAC_AS_PART
    s_uac_device->spk_itf_num = config->spk_itf_num;
    s_uac_device->mic_itf_num = config->mic_itf_num;
#else
#if SPEAK_CHANNEL_NUM
    s_uac_device->spk_itf_num = ITF_NUM_AUDIO_STREAMING_SPK;
#endif
#if MIC_CHANNEL_NUM
    s_uac_device->mic_itf_num = ITF_NUM_AUDIO_STREAMING_MIC;
#endif
#endif

    BaseType_t ret_val;
    if (!config->skip_tinyusb_init) {
        usb_phy_init();
        bool usb_init = tusb_init();
        if (!usb_init) {
            ESP_LOGE(TAG, "USB Device Stack Init Fail");
            return ESP_FAIL;
        }
        ret_val = xTaskCreatePinnedToCore(tusb_device_task, "TinyUSB", 4096, NULL, CONFIG_UAC_TINYUSB_TASK_PRIORITY,
                                          NULL, CONFIG_UAC_TINYUSB_TASK_CORE == -1 ? tskNO_AFFINITY : CONFIG_UAC_TINYUSB_TASK_CORE);
        ESP_RETURN_ON_FALSE(ret_val == pdPASS, ESP_FAIL, TAG, "Failed to create TinyUSB task");
    }

#if MIC_CHANNEL_NUM
    ret_val = xTaskCreatePinnedToCore(usb_mic_task, "usb_mic_task", 4096, NULL, CONFIG_UAC_MIC_TASK_PRIORITY,
                                      &s_uac_device->mic_task_handle, CONFIG_UAC_MIC_TASK_CORE == -1 ? tskNO_AFFINITY : CONFIG_UAC_MIC_TASK_CORE);
    ESP_RETURN_ON_FALSE(ret_val == pdPASS, ESP_FAIL, TAG, "Failed to create usb_mic task");
#endif

#if SPEAK_CHANNEL_NUM
    ret_val = xTaskCreatePinnedToCore(usb_spk_task, "usb_spk_task", 4096, NULL, CONFIG_UAC_SPK_TASK_PRIORITY,
                                      &s_uac_device->spk_task_handle, CONFIG_UAC_SPK_TASK_CORE == -1 ? tskNO_AFFINITY : CONFIG_UAC_SPK_TASK_CORE);
    ESP_RETURN_ON_FALSE(ret_val == pdPASS, ESP_FAIL, TAG, "Failed to create usb_spk task");
#endif

    ESP_LOGI(TAG, "UAC Device Start, Version: %d.%d.%d", USB_DEVICE_UAC_VER_MAJOR, USB_DEVICE_UAC_VER_MINOR, USB_DEVICE_UAC_VER_PATCH);
    return ESP_OK;
}

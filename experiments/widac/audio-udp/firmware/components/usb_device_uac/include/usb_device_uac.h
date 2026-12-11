/*
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "widac_mic_service.h"
#include "widac_spk_service.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef esp_err_t (*uac_output_cb_t)(uint8_t *buf, size_t len, void *cb_ctx);
typedef esp_err_t (*uac_input_cb_t)(uint8_t *buf, size_t len, size_t *bytes_read, void *cb_ctx);
typedef void (*uac_set_mute_cb_t)(uint32_t mute, void *cb_ctx);
typedef void (*uac_set_volume_cb_t)(uint32_t volume, void *cb_ctx);
/* Optional allocation-free epoch snapshot. Must not block or take application
 * locks: it can be called inside the UAC handoff critical section. NULL = 0. */
typedef uint32_t (*uac_input_epoch_cb_t)(void *cb_ctx);

typedef enum {
    UAC_STREAM_PLAYBACK = 1, /*!< Host-to-device speaker stream */
    UAC_STREAM_CAPTURE = 2,  /*!< Device-to-host microphone stream */
} uac_stream_direction_t;

typedef void (*uac_stream_state_cb_t)(uac_stream_direction_t direction, bool active, void *cb_ctx);

typedef enum {
    UAC_DEVICE_BUS_MOUNTED,
    UAC_DEVICE_BUS_UNMOUNTED,
    UAC_DEVICE_BUS_SUSPENDED,
    UAC_DEVICE_BUS_RESUMED,
} uac_device_bus_event_t;

/**
 * @brief USB UAC Device Config
 *
 */
typedef struct  {
    bool skip_tinyusb_init;                      /*!< if true, the Tinyusb and usb phy will not be initialized */
    uac_output_cb_t output_cb;                   /*!< callback function for UAC data output, if NULL, output will be disabled */
    uac_input_cb_t input_cb;                     /*!< callback function for UAC data input, if NULL, input will be disabled */
    uac_set_mute_cb_t set_mute_cb;               /*!< callback function for set mute, if NULL, the set mute request will be ignored */
    uac_set_volume_cb_t set_volume_cb;           /*!< callback function for set volume, if NULL, the set volume request will be ignored */
    uac_stream_state_cb_t stream_state_cb;       /*!< callback on host alternate-setting stream activation/deactivation */
    uac_input_epoch_cb_t input_epoch_cb;          /*!< Optional source-generation fence; used only by experimental microphone service */
    void *cb_ctx;                                /*!< callback context, for user specific usage */
#if CONFIG_USB_DEVICE_UAC_AS_PART
    int spk_itf_num;                             /*!< If CONFIG_USB_DEVICE_UAC_AS_PART is enabled, you need to provide the speaker interface number */
    int mic_itf_num;                             /*!< If CONFIG_USB_DEVICE_UAC_AS_PART is enabled, you need to provide the mic interface number */
#endif
} uac_device_config_t;

/**
 * @brief Initialize the USB Audio Class (UAC) device.
 *
 * @param config Pointer to the UAC device configuration structure.
 * @return
 *       - ESP_OK on success
 *       - ESP_FAIL on failure
 */
esp_err_t uac_device_init(uac_device_config_t *config);

/**
 * @brief Notify the component about TinyUSB mount, unmount, suspend or resume events.
 *
 * Composite applications that own TinyUSB's global callbacks should forward them here.
 */
void uac_device_notify_bus_event(uac_device_bus_event_t event);

/* Optional diagnostic snapshot, not a USB/HID wire contract. Returns false for
 * the untouched reference path. These are enqueue counters, not host delivery. */
bool uac_device_mic_service_snapshot(widac_mic_service_t *snapshot);
bool uac_device_mic_recovery_snapshot(widac_mic_recovery_window_t *snapshot);
/* Optional owned speaker handoff; callback-offered bytes are not delivery. */
bool uac_device_spk_service_snapshot(widac_spk_service_t *snapshot);

#ifdef __cplusplus
}
#endif

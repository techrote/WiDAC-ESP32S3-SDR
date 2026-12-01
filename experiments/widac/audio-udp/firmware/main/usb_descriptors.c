/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2019 Ha Thach (tinyusb.org)
 * Copyright (c) 2020 Jerzy Kasenbreg
 * Copyright (c) 2026 techrote (composite HID control/status additions)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "esp_mac.h"
#include "tusb.h"
#include "uac_descriptors.h"

enum {
    ITF_NUM_AUDIO_CONTROL = 0,
    ITF_NUM_AUDIO_STREAMING_SPK,
    ITF_NUM_AUDIO_STREAMING_MIC,
    ITF_NUM_HID,
    ITF_NUM_TOTAL,
};

#define WIDAC_USB_VID       0x303A
#define WIDAC_USB_PID       0x82D0
#define WIDAC_USB_BCD       0x0100
#define EPNUM_AUDIO_OUT     0x01
#define EPNUM_AUDIO_FB      0x81
#define EPNUM_AUDIO_IN      0x82
#define EPNUM_HID_IN        0x83
#define HID_REPORT_IN_LEN   56
#define HID_REPORT_FEATURE_LEN 56
#define HID_REPORT_WIFI_FEATURE_LEN 56
#define HID_REPORT_AUDIO_STARTUP_FEATURE_LEN 56
#define HID_REPORT_USB_TRANSPORT_FEATURE_LEN 56
#define HID_REPORT_UNDERFLOW_TRACE_FEATURE_LEN 56
#define HID_REPORT_OUT_LEN  8

static tusb_desc_device_t const desc_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = WIDAC_USB_VID,
    .idProduct = WIDAC_USB_PID,
    .bcdDevice = WIDAC_USB_BCD,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

uint8_t const *tud_descriptor_device_cb(void)
{
    return (uint8_t const *)&desc_device;
}

static uint8_t const hid_report_desc[] = {
    0x06, 0x00, 0xFF,             // Usage Page (Vendor Defined 0xFF00)
    0x09, 0x01,                   // Usage (TRN-01 control)
    0xA1, 0x01,                   // Collection (Application)
    0x85, 0x01,                   // Report ID 1: host-to-device command
    0x09, 0x10,                   // Usage (command payload)
    0x15, 0x00,                   // Logical Minimum (0)
    0x26, 0xFF, 0x00,             // Logical Maximum (255)
    0x75, 0x08,                   // Report Size (8 bits)
    0x95, HID_REPORT_OUT_LEN,     // Report Count (8 bytes)
    0x91, 0x02,                   // Output (Data, Variable, Absolute)
    0x85, 0x02,                   // Report ID 2: device-to-host status
    0x09, 0x11,                   // Usage (status payload)
    0x95, HID_REPORT_IN_LEN,      // Report Count (56 bytes)
    0x81, 0x02,                   // Input (Data, Variable, Absolute)
    0x85, 0x03,                   // Report ID 3: on-demand USB/HID diagnostics
    0x09, 0x12,                   // Usage (diagnostics payload)
    0x95, HID_REPORT_FEATURE_LEN, // Report Count (56 bytes)
    0xB1, 0x02,                   // Feature (Data, Variable, Absolute)
    0x85, 0x04,                   // Report ID 4: on-demand Wi-Fi/socket diagnostics
    0x09, 0x13,                   // Usage (Wi-Fi diagnostics payload)
    0x95, HID_REPORT_WIFI_FEATURE_LEN, // Report Count (56 bytes)
    0xB1, 0x02,                   // Feature (Data, Variable, Absolute)
    0x85, 0x05,                   // Report ID 5: on-demand audio playout diagnostics
    0x09, 0x14,                   // Usage (audio playout diagnostics payload)
    0x95, HID_REPORT_FEATURE_LEN, // Report Count (56 bytes)
    0xB1, 0x02,                   // Feature (Data, Variable, Absolute)
    0x85, 0x06,                   // Report ID 6: ASRC prefill versus hard-underflow diagnostics
    0x09, 0x15,                   // Usage (audio startup diagnostics payload)
    0x95, HID_REPORT_AUDIO_STARTUP_FEATURE_LEN, // Report Count (56 bytes)
    0xB1, 0x02,                   // Feature (Data, Variable, Absolute)
    0x85, 0x07,                   // Report ID 7: TinyUSB/DWC2 HID-IN lifecycle diagnostics
    0x09, 0x16,                   // Usage (USB transport diagnostics payload)
    0x95, HID_REPORT_USB_TRANSPORT_FEATURE_LEN, // Report Count (56 bytes)
    0xB1, 0x02,                   // Feature (Data, Variable, Absolute)
    0x85, 0x08,                   // Report ID 8: bounded recent hard-underflow event trace
    0x09, 0x17,                   // Usage (audio underflow trace payload)
    0x95, HID_REPORT_UNDERFLOW_TRACE_FEATURE_LEN, // Report Count (56 bytes)
    0xB1, 0x02,                   // Feature (Data, Variable, Absolute)
    0xC0,                         // End Collection
};

#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_AUDIO_DEVICE_DESC_LEN + TUD_HID_DESC_LEN)

static uint8_t const desc_configuration[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 100),
    TUD_AUDIO_DESCRIPTOR(ITF_NUM_AUDIO_CONTROL, 4, EPNUM_AUDIO_OUT, EPNUM_AUDIO_IN, EPNUM_AUDIO_FB),
    TUD_HID_DESCRIPTOR(ITF_NUM_HID, 7, HID_ITF_PROTOCOL_NONE, sizeof(hid_report_desc), EPNUM_HID_IN,
                       CFG_TUD_HID_EP_BUFSIZE, 10),
};

uint8_t const *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return desc_configuration;
}

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return hid_report_desc;
}

static char s_serial[13];
static bool s_serial_ready;
static uint16_t s_desc_string[64];
static char const *s_string_desc[] = {
    "",
    "WiDAC S3 Audio",
#if WIDAC_ROLE_TX
    "WiDAC UDP Source",
#else
    "WiDAC UDP Sink",
#endif
    NULL,
#if WIDAC_ROLE_TX
    "WiDAC UDP Source",
#else
    "WiDAC UDP Sink",
#endif
    "Playback",
    "Recording",
#if WIDAC_ROLE_TX
    "WiDAC UDP Source status",
#else
    "WiDAC UDP Sink status",
#endif
};

static void ensure_serial_string(void)
{
    if (s_serial_ready) {
        return;
    }

    uint8_t mac[6] = {0};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK) {
        (void)snprintf(s_serial, sizeof(s_serial), "%02X%02X%02X%02X%02X%02X",
                       mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    } else {
        (void)snprintf(s_serial, sizeof(s_serial), "TRN01000001");
    }
    s_string_desc[3] = s_serial;
    s_serial_ready = true;
}

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;

    if (index == 0) {
        s_desc_string[0] = (uint16_t)((TUSB_DESC_STRING << 8) | 4);
        s_desc_string[1] = 0x0409;
        return s_desc_string;
    }
    if (index >= (sizeof(s_string_desc) / sizeof(s_string_desc[0]))) {
        return NULL;
    }
    if (index == 3) {
        ensure_serial_string();
    }

    char const *text = s_string_desc[index];
    if (text == NULL) {
        return NULL;
    }
    size_t count = strlen(text);
    if (count > 63) {
        count = 63;
    }
    for (size_t i = 0; i < count; ++i) {
        s_desc_string[1 + i] = (uint8_t)text[i];
    }
    s_desc_string[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * count + 2));
    return s_desc_string;
}

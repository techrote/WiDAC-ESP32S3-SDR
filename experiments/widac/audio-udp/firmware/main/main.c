#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <math.h>
#include <sys/time.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_ap_get_sta_list.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "lwip/inet.h"
#include "lwip/ip4_addr.h"
#include "lwip/sockets.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "tusb.h"
#include "usb_device_uac.h"

#include "widac_frame_ring.h"
#include "widac_jitter.h"
#include "widac_underflow_trace.h"
#include "widac_wire.h"
#if WIDAC_DUPLEX_EXPERIMENT
#include "widac_reverse_audio.h"
#endif
#ifdef WIDAC_RX_CLOCK_V2
#include "widac_clock_candidate.h"
#endif
#if WIDAC_RX_ADAPTIVE_ASRC
#include "widac_adaptive_clock.h"
#endif
#if WIDAC_RX_ADAPTIVE_JITTER
#include "widac_adaptive_playout.h"
#endif
#if WIDAC_RX_PACKET_RECOVERY
#include "widac_packet_recovery.h"
#endif
#if WIDAC_RX_RUNTIME_METRICS
#include "esp_heap_caps.h"
#include "widac_runtime_metrics.h"
#endif

#ifndef WIDAC_ROLE_TX
#error WIDAC_ROLE_TX must be set by the build profile
#endif
#ifndef WIDAC_WIFI_COUNTRY_CODE
#define WIDAC_WIFI_COUNTRY_CODE "01"
#endif
#ifndef WIDAC_NETWORK_TAG
#define WIDAC_NETWORK_TAG "LINK-24"
#endif

#define WIDAC_SSID "WIDAC-" WIDAC_NETWORK_TAG
#define WIDAC_PASSWORD "widac-s3-link"
#define WIDAC_UDP_PORT 49000
#if WIDAC_DUPLEX_EXPERIMENT
_Static_assert(WIDAC_REVERSE_PORT == WIDAC_UDP_PORT + 1u,
               "Reverse experiment must use its distinct UDP port");
_Static_assert(WIDAC_REVERSE_EXPERIMENT_VERSION == 1u,
               "Review adapter and receipt before changing reverse experiment version");
#endif
#define WIDAC_UDP_PERIOD_MS 5
#define WIDAC_TX_ASRC_TARGET_FRAMES 720u
#ifndef WIDAC_RX_PROFILE_NAME
#define WIDAC_RX_PROFILE_NAME "original"
#endif
#ifndef WIDAC_RX_TARGET_FRAMES
#ifdef WIDAC_RX_CLOCK_V2
#define WIDAC_RX_TARGET_FRAMES 1200u
#else
#define WIDAC_RX_TARGET_FRAMES 960u
#endif
#endif
#define WIDAC_RX_ASRC_TARGET_FRAMES WIDAC_RX_TARGET_FRAMES
#if WIDAC_RX_ADAPTIVE_ASRC
#define WIDAC_RX_READ_ASRC(r,a,out,n,t,u) \
    widac_frame_ring_read_adaptive((r), &s_rx_adaptive_asrc, (out), (n), (t), (u))
#elif defined(WIDAC_RX_CLOCK_V2)
#define WIDAC_RX_READ_ASRC widac_frame_ring_read_asrc_v2
#else
#define WIDAC_RX_READ_ASRC widac_frame_ring_read_asrc
#endif
_Static_assert(WIDAC_RX_ASRC_TARGET_FRAMES >= 480u &&
               WIDAC_RX_ASRC_TARGET_FRAMES + 960u <= WIDAC_FRAME_RING_CAPACITY,
               "RX target and idle reserve must fit the fixed internal-SRAM ring");
#define WIDAC_RX_PREFILL_FRAMES (WIDAC_RX_ASRC_TARGET_FRAMES + 960u)
#define WIDAC_TX_TASK_PRIORITY 4
#define WIDAC_REPORT_BYTES 56u
#define WIDAC_STATUS_VERSION 2u
#define WIDAC_HID_DIAGNOSTICS_VERSION 1u
#define WIDAC_WIFI_DIAGNOSTICS_VERSION 1u

_Static_assert(WIDAC_UNDERFLOW_TRACE_PAYLOAD_BYTES == WIDAC_REPORT_BYTES,
               "WiDAC underflow trace Feature payload size");
#define WIDAC_WIFI_DIAGNOSTICS_SAMPLE_MS 1000u

extern void widac_tinyusb_hid_in_diag_snapshot(uint32_t *dcd_complete_count,
                                                uint32_t *event_received_count,
                                                uint32_t *event_queued_count,
                                                uint32_t *event_queue_failed_count,
                                                uint32_t *event_dispatched_count,
                                                uint32_t *last_event_length,
                                                uint32_t *last_event_result);

#define WIDAC_WIFI_FLAG_LINK_UP       (1u << 0)
#define WIDAC_WIFI_FLAG_LOCAL_IP       (1u << 1)
#define WIDAC_WIFI_FLAG_SOCKET_READY  (1u << 2)
#define WIDAC_WIFI_FLAG_BSSID_HASH    (1u << 3)
#define WIDAC_WIFI_FLAG_STATION_HASH  (1u << 4)
#define WIDAC_WIFI_FLAG_PEER_IPV4     (1u << 5)

typedef struct {
    uint8_t version;
    uint8_t role;
    uint16_t sequence;
    uint32_t tx_usb_frames;
    uint32_t tx_ring_dropped;
    uint32_t tx_source_underflow;
    uint32_t tx_datagrams;
    uint32_t tx_send_errors;
    uint32_t rx_datagrams;
    uint32_t rx_bad_datagrams;
    uint32_t rx_accepted;
    uint32_t rx_missing_packets;
    uint32_t rx_usb_underflow;
    uint32_t rx_ring_dropped;
    uint32_t rx_session_resets;
    uint16_t audio_ring_frames;
    int16_t audio_asrc_correction_ppm;
} __attribute__((packed)) widac_status_report_t;

_Static_assert(sizeof(widac_status_report_t) == WIDAC_REPORT_BYTES, "WiDAC HID report size");

typedef struct {
    uint8_t version;
    uint8_t role;
    uint16_t flags;
    uint32_t status_task_cycles;
    uint32_t not_mounted_skips;
    uint32_t not_ready_skips;
    uint32_t report_attempts;
    uint32_t report_accepted;
    uint32_t report_rejected;
    uint32_t report_completed;
    uint32_t report_failed;
    uint32_t last_loop_interval_us;
    uint32_t max_loop_interval_us;
    uint32_t last_report_attempt_ms;
    uint32_t last_report_complete_ms;
    uint32_t uptime_ms;
} __attribute__((packed)) widac_hid_diagnostics_report_t;

_Static_assert(sizeof(widac_hid_diagnostics_report_t) == WIDAC_REPORT_BYTES,
               "WiDAC HID diagnostics report size");

typedef struct {
    uint8_t version;
    uint8_t role;
    uint8_t mode;
    uint8_t channel;
    uint16_t flags;
    uint16_t ap_client_count;
    uint32_t local_ipv4;
    uint16_t local_udp_port;
    uint16_t peer_udp_port;
    uint32_t peer_ipv4;
    uint32_t ap_bssid_hash32;
    uint32_t station_mac_hash32;
    uint32_t last_udp_event_ms;
    uint32_t udp_worker_heartbeat_ms;
    uint32_t wifi_join_events;
    uint32_t wifi_leave_events;
    uint32_t socket_errors;
    uint32_t last_socket_errno;
    int16_t rssi_dbm;
    uint16_t sample_period_ms;
} __attribute__((packed)) widac_wifi_diagnostics_report_t;

_Static_assert(sizeof(widac_wifi_diagnostics_report_t) == WIDAC_REPORT_BYTES,
               "WiDAC Wi-Fi diagnostics report size");

typedef struct {
    uint8_t version;
    uint8_t role;
    uint16_t flags;
    uint32_t uptime_ms;
    uint32_t last_underflow_uptime_ms;
    uint16_t last_underflow_available_frames;
    uint16_t last_underflow_callback_frames;
    uint16_t last_underflow_missing_frames;
    uint16_t ring_current_frames;
    uint16_t ring_min_frames;
    uint16_t ring_max_frames;
    uint16_t jitter_current_packets;
    uint16_t jitter_min_packets;
    uint16_t jitter_max_packets;
    uint16_t callback_last_us;
    uint16_t callback_max_us;
    uint16_t playout_last_interval_us;
    uint16_t playout_max_interval_us;
    uint16_t playout_last_work_us;
    uint16_t playout_max_work_us;
    uint16_t packet_last_interarrival_us;
    uint16_t packet_max_interarrival_us;
    uint32_t underflow_event_count;
    uint32_t underflow_frames;
    uint16_t last_underflow_reason;
} __attribute__((packed)) widac_audio_diagnostics_report_t;

_Static_assert(sizeof(widac_audio_diagnostics_report_t) == WIDAC_REPORT_BYTES,
               "WiDAC audio diagnostics report size");

typedef struct {
    uint8_t version;
    uint8_t role;
    uint16_t flags;
    uint32_t uptime_ms;
    uint32_t prefill_wait_frames;
    uint32_t prefill_wait_events;
    uint32_t hard_underflow_frames;
    uint32_t hard_underflow_events;
    uint32_t session_reset_silence_frames;
    uint32_t session_reset_silence_events;
    uint32_t last_prefill_uptime_ms;
    uint32_t last_hard_underflow_uptime_ms;
    uint32_t last_session_reset_silence_uptime_ms;
    uint16_t target_frames;
    uint16_t callback_frames;
    uint16_t stream_start_available_frames;
    int16_t stream_start_correction_ppm;
    uint32_t stream_prefill_trimmed_frames;
} __attribute__((packed)) widac_audio_startup_diagnostics_report_t;

_Static_assert(sizeof(widac_audio_startup_diagnostics_report_t) == WIDAC_REPORT_BYTES,
               "WiDAC audio startup diagnostics report size");

typedef struct {
    uint8_t version;
    uint8_t role;
    uint16_t flags;
    uint32_t uptime_ms;
    uint32_t dcd_complete_count;
    uint32_t event_received_count;
    uint32_t event_queued_count;
    uint32_t event_queue_failed_count;
    uint32_t event_dispatched_count;
    uint32_t app_report_completed_count;
    uint32_t last_event_length;
    uint32_t last_event_result;
    uint8_t reserved[16];
} __attribute__((packed)) widac_usb_transport_diagnostics_report_t;

_Static_assert(sizeof(widac_usb_transport_diagnostics_report_t) == 56u,
               "WiDAC USB transport diagnostics report size");

typedef struct {
    _Atomic uint32_t tx_usb_frames;
    _Atomic uint32_t tx_ring_dropped;
    _Atomic uint32_t tx_source_underflow;
    _Atomic uint32_t tx_datagrams;
    _Atomic uint32_t tx_send_errors;
    _Atomic uint32_t rx_datagrams;
    _Atomic uint32_t rx_bad_datagrams;
    _Atomic uint32_t rx_accepted;
    _Atomic uint32_t rx_usb_underflow;
    _Atomic uint32_t rx_ring_dropped;
} widac_stats_t;

static const char *TAG = "widac";
static widac_stats_t s_stats;
#if WIDAC_ROLE_TX
static _Atomic uint32_t s_tx_last_send_errno;
static _Atomic uint32_t s_tx_send_would_block;
static _Atomic uint32_t s_tx_send_no_buffer;
static _Atomic uint32_t s_tx_send_other_errors;
static _Atomic uint32_t s_tx_ap_join_events;
static _Atomic uint32_t s_tx_ap_leave_events;
#endif
#if WIDAC_ROLE_TX || !WIDAC_RX_COMPACT_RAM
static widac_frame_ring_t s_tx_ring;
#endif
static widac_frame_ring_t s_rx_ring;
#if WIDAC_ROLE_TX
static widac_asrc_t s_tx_asrc;
#else
#if WIDAC_RX_ADAPTIVE_ASRC
static widac_adaptive_asrc_t s_rx_adaptive_asrc;
#define s_rx_asrc (s_rx_adaptive_asrc.core)
#else
static widac_asrc_t s_rx_asrc;
#endif
#endif
static widac_jitter_t s_jitter;
#if WIDAC_RX_PACKET_RECOVERY
static widac_packet_recovery_t s_packet_recovery; /* only playout task mutates */
static _Atomic uint32_t s_packet_recovery_missing;
static _Atomic uint32_t s_packet_recovery_concealed;
static _Atomic uint32_t s_packet_recovery_hard_zero;
static _Atomic uint32_t s_packet_recovery_modified;
#endif
#if WIDAC_RX_ADAPTIVE_JITTER
static widac_adaptive_playout_t s_adaptive_playout;
static _Atomic bool s_rx_transport_healthy;
#endif
static portMUX_TYPE s_jitter_lock = portMUX_INITIALIZER_UNLOCKED;
#if !WIDAC_ROLE_TX
static portMUX_TYPE s_rx_last_accepted_packet_time_lock = portMUX_INITIALIZER_UNLOCKED;
static uint64_t s_rx_last_accepted_packet_time_us;
#if WIDAC_RX_ADAPTIVE_ASRC
/* All ring callers are tasks. Higher-order DSP must not disable interrupts for
 * an entire audio block. Priority inheritance applies; no I/O or allocation is
 * performed while held. The actual maximum hold time needs target measurement. */
static StaticSemaphore_t s_rx_ring_mutex_storage;
static SemaphoreHandle_t s_rx_ring_mutex;
#define RX_RING_RAW_ENTER() do { BaseType_t taken = xSemaphoreTake(s_rx_ring_mutex, portMAX_DELAY); configASSERT(taken == pdTRUE); (void)taken; } while (0)
#define RX_RING_RAW_EXIT() do { BaseType_t given = xSemaphoreGive(s_rx_ring_mutex); configASSERT(given == pdTRUE); (void)given; } while (0)
#else
static portMUX_TYPE s_rx_ring_lock = portMUX_INITIALIZER_UNLOCKED;
#define RX_RING_RAW_ENTER() portENTER_CRITICAL(&s_rx_ring_lock)
#define RX_RING_RAW_EXIT() portEXIT_CRITICAL(&s_rx_ring_lock)
#endif
#if WIDAC_RX_RUNTIME_METRICS
static widac_runtime_histogram_t s_rx_callback_time, s_rx_lock_wait_time, s_rx_lock_hold_time;
static uint32_t s_rx_lock_acquired_us, s_rx_lock_wait_us; /* protected by ring ownership */
static TaskHandle_t s_rx_receiver_task, s_rx_playout_task;
static _Atomic uintptr_t s_rx_capture_task;
#define WIDAC_RX_RECEIVER_HANDLE (&s_rx_receiver_task)
#define WIDAC_RX_PLAYOUT_HANDLE (&s_rx_playout_task)
static void rx_ring_enter_measured(void)
{
    const uint32_t before = (uint32_t)esp_timer_get_time();
    RX_RING_RAW_ENTER();
    s_rx_lock_acquired_us = (uint32_t)esp_timer_get_time();
    s_rx_lock_wait_us = s_rx_lock_acquired_us - before;
}
static void rx_ring_exit_measured(void)
{
    const uint32_t held = (uint32_t)esp_timer_get_time() - s_rx_lock_acquired_us;
    const uint32_t waited = s_rx_lock_wait_us;
    RX_RING_RAW_EXIT();
    widac_runtime_histogram_record(&s_rx_lock_wait_time, waited);
    widac_runtime_histogram_record(&s_rx_lock_hold_time, held);
}
#define RX_RING_ENTER() rx_ring_enter_measured()
#define RX_RING_EXIT() rx_ring_exit_measured()
#else
#define WIDAC_RX_RECEIVER_HANDLE NULL
#define WIDAC_RX_PLAYOUT_HANDLE NULL
#define RX_RING_ENTER() RX_RING_RAW_ENTER()
#define RX_RING_EXIT() RX_RING_RAW_EXIT()
#endif
#if WIDAC_RX_RATE_ESTIMATOR
static widac_rate_observer_t s_rate_observer; /* receiver task only */
static portMUX_TYPE s_rx_frontier_lock = portMUX_INITIALIZER_UNLOCKED;
static uint64_t s_rx_output_frontier; /* actual microphone callback requests */
#if WIDAC_RX_OBSERVER_PHASE
static uint64_t s_rx_output_event_us; /* same-demand frontier timestamp, not delivery */
#endif
static _Atomic uint32_t s_rx_observer_generation;
static _Atomic int32_t s_rx_observer_ppm;
static _Atomic bool s_rx_observer_valid;
#endif
#endif
static _Atomic bool s_wifi_connected;
static _Atomic uint32_t s_rx_reset_generation;
static _Atomic bool s_udp_socket_ready;
static _Atomic uint32_t s_udp_local_port;
static _Atomic uint32_t s_udp_peer_ipv4;
static _Atomic uint32_t s_udp_peer_port;
static _Atomic uint32_t s_last_udp_event_ms;
static _Atomic uint32_t s_udp_worker_heartbeat_ms;
static _Atomic uint32_t s_wifi_join_events;
static _Atomic uint32_t s_wifi_leave_events;
static _Atomic uint32_t s_socket_errors;
static _Atomic uint32_t s_last_socket_errno;
static portMUX_TYPE s_wifi_diagnostics_lock = portMUX_INITIALIZER_UNLOCKED;
static widac_wifi_diagnostics_report_t s_wifi_diagnostics;
static esp_netif_t *s_wifi_netif;
#if !WIDAC_ROLE_TX
static _Atomic uint32_t s_rx_stream_generation;
static _Atomic uint32_t s_rx_asrc_generation;
static _Atomic uint32_t s_rx_asrc_stream_generation;
#ifdef WIDAC_RX_CLOCK_V2
/* Ring epoch is owned under s_rx_ring_lock, shared by producer and consumer. */
static uint32_t s_rx_ring_epoch;
static _Atomic uint32_t s_rx_clock_hold_budgets;
static _Atomic uint32_t s_rx_clock_extra_budgets;
static _Atomic uint32_t s_rx_clock_stale_frames;
#endif
#endif
static _Atomic int32_t s_asrc_correction_ppm;
static _Atomic uint16_t s_hid_sequence;
typedef struct {
    _Atomic uint32_t status_task_cycles;
    _Atomic uint32_t not_mounted_skips;
    _Atomic uint32_t not_ready_skips;
    _Atomic uint32_t report_attempts;
    _Atomic uint32_t report_accepted;
    _Atomic uint32_t report_rejected;
    _Atomic uint32_t report_completed;
    _Atomic uint32_t report_failed;
    _Atomic uint32_t last_loop_interval_us;
    _Atomic uint32_t max_loop_interval_us;
    _Atomic uint32_t last_report_attempt_ms;
    _Atomic uint32_t last_report_complete_ms;
} widac_hid_diagnostics_stats_t;
static widac_hid_diagnostics_stats_t s_hid_diagnostics;
#if !WIDAC_ROLE_TX
static _Atomic uint32_t s_last_rx_capture_ms;
static _Atomic bool s_rx_stream_active;
static _Atomic uint32_t s_rx_last_packet_time_us;
static _Atomic uint32_t s_rx_packet_last_interarrival_us;
static _Atomic uint32_t s_rx_packet_max_interarrival_us;
static _Atomic uint32_t s_rx_underflow_event_count;
static _Atomic uint32_t s_rx_prefill_wait_frames;
static _Atomic uint32_t s_rx_prefill_wait_events;
static _Atomic uint32_t s_rx_prefill_last_uptime_ms;
static _Atomic uint32_t s_rx_hard_underflow_frames;
static _Atomic uint32_t s_rx_hard_underflow_events;
static _Atomic uint32_t s_rx_hard_underflow_last_uptime_ms;
static _Atomic uint32_t s_rx_session_reset_silence_frames;
static _Atomic uint32_t s_rx_session_reset_silence_events;
static _Atomic uint32_t s_rx_session_reset_silence_last_uptime_ms;
static _Atomic uint32_t s_rx_stream_prefill_trimmed_frames;
static _Atomic uint32_t s_rx_stream_start_available_frames;
static _Atomic int32_t s_rx_stream_start_correction_ppm;
static _Atomic uint32_t s_rx_last_underflow_uptime_ms;
static _Atomic uint32_t s_rx_last_underflow_available_frames;
static _Atomic uint32_t s_rx_last_underflow_callback_frames;
static _Atomic uint32_t s_rx_last_underflow_missing_frames;
static _Atomic uint32_t s_rx_last_underflow_reason;
static _Atomic uint32_t s_rx_callback_last_us;
static _Atomic uint32_t s_rx_callback_max_us;
static _Atomic uint32_t s_rx_playout_last_interval_us;
static _Atomic uint32_t s_rx_playout_max_interval_us;
static _Atomic uint32_t s_rx_playout_last_work_us;
static _Atomic uint32_t s_rx_playout_max_work_us;
static _Atomic uint32_t s_rx_ring_min_frames = UINT32_MAX;
static _Atomic uint32_t s_rx_ring_max_frames;
static _Atomic uint32_t s_rx_jitter_min_packets = UINT32_MAX;
static _Atomic uint32_t s_rx_jitter_max_packets;
static portMUX_TYPE s_rx_underflow_trace_lock = portMUX_INITIALIZER_UNLOCKED;
static widac_underflow_trace_event_t s_rx_underflow_trace[WIDAC_UNDERFLOW_TRACE_CAPACITY];
static uint32_t s_rx_underflow_trace_total_events;
static uint32_t s_rx_underflow_trace_overwritten_events;
static uint8_t s_rx_underflow_trace_next;
static uint8_t s_rx_underflow_trace_count;
static _Atomic uint8_t s_rx_last_playout_result;
#endif
#if WIDAC_ROLE_TX
static _Atomic uint32_t s_last_tx_callback_ms;
static _Atomic uint32_t s_tx_session_generation;
static _Atomic bool s_tx_stream_active;
#endif
static _Atomic uint32_t s_tx_gain_q16 = UINT32_C(65536);
static _Atomic bool s_tx_muted;

#if !WIDAC_ROLE_TX
static void rx_asrc_reset(void)
{
#if WIDAC_RX_ADAPTIVE_ASRC
    widac_adaptive_asrc_init(&s_rx_adaptive_asrc,
        (widac_resampler_kind_t)WIDAC_RX_KERNEL, WIDAC_RX_RECOVERY != 0);
#if WIDAC_RX_V2_CONTROL
    widac_adaptive_asrc_set_v2_control(&s_rx_adaptive_asrc, true);
#endif
#if WIDAC_RX_PHASE_SERVO
    widac_adaptive_asrc_set_phase_servo(&s_rx_adaptive_asrc, true);
#endif
#else
    memset(&s_rx_asrc, 0, sizeof(s_rx_asrc));
#endif
}

#if WIDAC_RX_LIFECYCLE
/* This callback is called inside the UAC handoff lock; keep it lock-free. */
static uint32_t rx_input_epoch(void *context)
{
    (void)context;
    return atomic_load_explicit(&s_rx_reset_generation, memory_order_acquire);
}
#endif

#if WIDAC_RX_RATE_ESTIMATOR
static void rx_rate_invalidate(void)
{
    portENTER_CRITICAL(&s_rx_frontier_lock);
    atomic_store_explicit(&s_rx_observer_valid, false, memory_order_release);
    atomic_fetch_add_explicit(&s_rx_observer_generation, 1, memory_order_acq_rel);
#if WIDAC_RX_OBSERVER_PHASE
    s_rx_output_event_us = 0;
#endif
    portEXIT_CRITICAL(&s_rx_frontier_lock);
}
#endif
#endif

#if WIDAC_DUPLEX_EXPERIMENT && WIDAC_ROLE_TX
static uint32_t reverse_input_epoch(void *context)
{
    (void)context;
    return widac_reverse_audio_epoch();
}
#endif

static void add_counter(_Atomic uint32_t *counter, uint32_t value)
{
    atomic_fetch_add_explicit(counter, value, memory_order_relaxed);
}

static void update_max_counter(_Atomic uint32_t *counter, uint32_t value)
{
    uint32_t previous = atomic_load_explicit(counter, memory_order_relaxed);
    while (value > previous &&
           !atomic_compare_exchange_weak_explicit(counter, &previous, value,
               memory_order_relaxed, memory_order_relaxed)) { }
}

#if !WIDAC_ROLE_TX
static void update_min_counter(_Atomic uint32_t *counter, uint32_t value)
{
    uint32_t previous = atomic_load_explicit(counter, memory_order_relaxed);
    while (value < previous &&
           !atomic_compare_exchange_weak_explicit(counter, &previous, value,
               memory_order_relaxed, memory_order_relaxed)) { }
}

static uint16_t clamp_u16(uint32_t value)
{
    return value > UINT16_MAX ? UINT16_MAX : (uint16_t)value;
}

static void record_rx_ring_level(uint32_t frames)
{
    update_min_counter(&s_rx_ring_min_frames, frames);
    update_max_counter(&s_rx_ring_max_frames, frames);
}

static void record_rx_jitter_level(uint32_t packets)
{
    update_min_counter(&s_rx_jitter_min_packets, packets);
    update_max_counter(&s_rx_jitter_max_packets, packets);
}

static void record_rx_callback(uint32_t started_us, uint32_t frames,
                               uint32_t available_frames, uint32_t missing_frames,
                               uint32_t reason)
{
    const uint64_t now_us64 = (uint64_t)esp_timer_get_time();
    const uint32_t now_us = (uint32_t)now_us64;
    const uint32_t duration_us = now_us - started_us;
#if WIDAC_RX_RUNTIME_METRICS
    widac_runtime_histogram_record(&s_rx_callback_time, duration_us);
#endif
    atomic_store_explicit(&s_rx_callback_last_us, duration_us, memory_order_relaxed);
    update_max_counter(&s_rx_callback_max_us, duration_us);
    if (missing_frames != 0) {
        atomic_fetch_add_explicit(&s_rx_underflow_event_count, 1, memory_order_relaxed);
        atomic_store_explicit(&s_rx_last_underflow_uptime_ms,
                              widac_underflow_trace_ms32_from_us(now_us64),
                              memory_order_relaxed);
        atomic_store_explicit(&s_rx_last_underflow_available_frames, available_frames,
                              memory_order_relaxed);
        atomic_store_explicit(&s_rx_last_underflow_callback_frames, frames,
                              memory_order_relaxed);
        atomic_store_explicit(&s_rx_last_underflow_missing_frames, missing_frames,
                              memory_order_relaxed);
        atomic_store_explicit(&s_rx_last_underflow_reason, reason, memory_order_relaxed);
    }
}

static void record_rx_underflow_class(bool prefill_wait, uint32_t missing_frames)
{
    if (missing_frames == 0) return;
    const uint32_t now_ms = (uint32_t)((uint64_t)esp_timer_get_time() / 1000u);
    if (prefill_wait) {
        add_counter(&s_rx_prefill_wait_frames, missing_frames);
        add_counter(&s_rx_prefill_wait_events, 1);
        atomic_store_explicit(&s_rx_prefill_last_uptime_ms, now_ms, memory_order_relaxed);
    } else {
        add_counter(&s_rx_hard_underflow_frames, missing_frames);
        add_counter(&s_rx_hard_underflow_events, 1);
        atomic_store_explicit(&s_rx_hard_underflow_last_uptime_ms, now_ms,
                              memory_order_relaxed);
    }
}

static void record_rx_hard_underflow_trace(uint32_t missing_frames,
                                           uint32_t available_frames,
                                           uint32_t callback_frames,
                                           uint32_t ring_read_index,
                                           uint32_t ring_write_index,
                                           uint64_t asrc_phase_q16,
                                           int32_t asrc_correction_ppm)
{
    widac_underflow_trace_event_t event = {0};
    portENTER_CRITICAL(&s_rx_last_accepted_packet_time_lock);
    const uint64_t last_accepted_packet_time_us = s_rx_last_accepted_packet_time_us;
    portEXIT_CRITICAL(&s_rx_last_accepted_packet_time_lock);
    const uint64_t now_us64 = (uint64_t)esp_timer_get_time();
    const uint64_t packet_age_us64 = last_accepted_packet_time_us == 0 ||
        now_us64 < last_accepted_packet_time_us
        ? UINT64_MAX : now_us64 - last_accepted_packet_time_us;
    const uint32_t packet_age_us = packet_age_us64 > UINT32_MAX
        ? UINT32_MAX : (uint32_t)packet_age_us64;
    event.uptime_ms = widac_underflow_trace_ms32_from_us(now_us64);
    event.missing_frames = missing_frames;
    event.available_frames = available_frames;
    event.callback_frames = callback_frames;
    event.ring_read_index = ring_read_index & (WIDAC_FRAME_RING_CAPACITY - 1u);
    event.ring_write_index = ring_write_index & (WIDAC_FRAME_RING_CAPACITY - 1u);
    event.asrc_phase_q16 = (uint16_t)(asrc_phase_q16 & UINT64_C(0xFFFF));
    event.asrc_correction_ppm = asrc_correction_ppm;
    event.packet_age_us = packet_age_us;
    event.last_playout_result = atomic_load_explicit(&s_rx_last_playout_result,
                                                      memory_order_relaxed);

    /* Do not nest the jitter and ring locks. The callback captured the ring/ASRC
     * state while holding the ring lock; this is a later, independently locked
     * jitter snapshot with the event timestamp bounding the small separation. */
    portENTER_CRITICAL(&s_jitter_lock);
    event.jitter_queued = s_jitter.queued;
    const uint32_t expected_sequence = s_jitter.expected_sequence;
    portEXIT_CRITICAL(&s_jitter_lock);
    event.expected_sequence = expected_sequence;

    portENTER_CRITICAL(&s_rx_underflow_trace_lock);
    if (s_rx_underflow_trace_count == WIDAC_UNDERFLOW_TRACE_CAPACITY) {
        s_rx_underflow_trace_overwritten_events++;
    } else {
        s_rx_underflow_trace_count++;
    }
    s_rx_underflow_trace[s_rx_underflow_trace_next] = event;
    s_rx_underflow_trace_next = (uint8_t)((s_rx_underflow_trace_next + 1u) %
                                           WIDAC_UNDERFLOW_TRACE_CAPACITY);
    s_rx_underflow_trace_total_events++;
    portEXIT_CRITICAL(&s_rx_underflow_trace_lock);
}

static void record_rx_session_reset_silence(uint32_t missing_frames)
{
    if (missing_frames == 0) return;
    const uint32_t now_ms = (uint32_t)((uint64_t)esp_timer_get_time() / 1000u);
    add_counter(&s_rx_session_reset_silence_frames, missing_frames);
    add_counter(&s_rx_session_reset_silence_events, 1);
    atomic_store_explicit(&s_rx_session_reset_silence_last_uptime_ms, now_ms,
                          memory_order_relaxed);
}
#endif

#if WIDAC_ROLE_TX && !WIDAC_DUPLEX_EXPERIMENT
static void zero_capture(uint8_t *buffer, size_t length, size_t *bytes_read)
{
    memset(buffer, 0, length);
    *bytes_read = length;
}
#endif

static esp_err_t playback_cb(uint8_t *buffer, size_t length, void *context)
{
    (void)context;
    const uint32_t frames = (uint32_t)(length / WIDAC_FRAME_BYTES);
    const uint32_t invalid = (uint32_t)(length % WIDAC_FRAME_BYTES);
    add_counter(&s_stats.tx_usb_frames, frames);
#if WIDAC_ROLE_TX || WIDAC_DUPLEX_EXPERIMENT
#if WIDAC_ROLE_TX
    const uint32_t now_ms = (uint32_t)((uint64_t)esp_timer_get_time() / 1000u);
    atomic_store_explicit(&s_last_tx_callback_ms, now_ms, memory_order_release);
#endif
    int16_t *samples = (int16_t *)buffer;
    const uint32_t gain = atomic_load_explicit(&s_tx_gain_q16, memory_order_relaxed);
    const bool muted = atomic_load_explicit(&s_tx_muted, memory_order_relaxed);
    if (muted) {
        memset(buffer, 0, (size_t)frames * WIDAC_FRAME_BYTES);
    } else if (gain != UINT32_C(65536)) {
        for (uint32_t i = 0; i < frames * WIDAC_CHANNELS; ++i) {
            int64_t product = (int64_t)samples[i] * gain;
            int64_t magnitude = product < 0 ? -product : product;
            int64_t scaled = (magnitude + 32768) >> 16;
            if (product < 0) scaled = -scaled;
            if (scaled > INT16_MAX) scaled = INT16_MAX;
            if (scaled < INT16_MIN) scaled = INT16_MIN;
            samples[i] = (int16_t)scaled;
        }
    }
#if WIDAC_ROLE_TX
    const uint32_t accepted = widac_frame_ring_write(&s_tx_ring, (const int16_t *)buffer, frames);
    add_counter(&s_stats.tx_ring_dropped, frames - accepted);
#endif
#else
    (void)buffer;
#endif
    if (invalid != 0) {
        ESP_LOGW(TAG, "playback callback returned %u non-frame bytes", (unsigned)invalid);
    }
#if WIDAC_DUPLEX_EXPERIMENT && !WIDAC_ROLE_TX
    return widac_reverse_audio_playback(buffer, length);
#else
    return ESP_OK;
#endif
}

static esp_err_t capture_cb(uint8_t *buffer, size_t length, size_t *bytes_read, void *context)
{
    (void)context;
#if WIDAC_ROLE_TX
#if WIDAC_DUPLEX_EXPERIMENT
    return widac_reverse_audio_capture(buffer, length, bytes_read);
#else
    zero_capture(buffer, length, bytes_read);
    return ESP_OK;
#endif
#else
#if WIDAC_RX_OBSERVER_PHASE
    const uint64_t callback_event_us = (uint64_t)esp_timer_get_time();
    const uint32_t callback_started_us = (uint32_t)callback_event_us;
#else
    const uint32_t callback_started_us = (uint32_t)esp_timer_get_time();
#endif
#if WIDAC_RX_RUNTIME_METRICS
    atomic_store_explicit(&s_rx_capture_task, (uintptr_t)xTaskGetCurrentTaskHandle(), memory_order_relaxed);
#endif
    const uint32_t frames = (uint32_t)(length / WIDAC_FRAME_BYTES);
    const uint32_t invalid = (uint32_t)(length % WIDAC_FRAME_BYTES);
#if WIDAC_RX_RATE_ESTIMATOR
    /* Counts actual UAC production demand, including explicit silence. In
     * usb-demand mode it follows endpoint capacity, not a nominal task clock. */
    portENTER_CRITICAL(&s_rx_frontier_lock);
    s_rx_output_frontier += frames;
#if WIDAC_RX_OBSERVER_PHASE
    s_rx_output_event_us = callback_event_us;
#endif
    const int32_t callback_rate_ppm = atomic_load_explicit(&s_rx_observer_ppm, memory_order_relaxed);
    const bool callback_rate_valid = atomic_load_explicit(&s_rx_observer_valid, memory_order_relaxed);
    const uint32_t callback_rate_generation = atomic_load_explicit(&s_rx_observer_generation, memory_order_relaxed);
    portEXIT_CRITICAL(&s_rx_frontier_lock);
#endif
    const uint32_t now_ms = (uint32_t)((uint64_t)esp_timer_get_time() / 1000u);
    const uint32_t previous_ms = atomic_exchange_explicit(&s_last_rx_capture_ms, now_ms,
                                                           memory_order_acq_rel);
    if (previous_ms != 0 && now_ms - previous_ms > 100u) {
        /* Capture inactivity is not a network/session reset: keep the rolling fresh prefill. */
        RX_RING_ENTER();
        rx_asrc_reset();
        RX_RING_EXIT();
        atomic_store_explicit(&s_asrc_correction_ppm, 0, memory_order_relaxed);
    }
    RX_RING_ENTER();
    const uint32_t generation = atomic_load_explicit(&s_rx_reset_generation, memory_order_acquire);
    if (generation != atomic_load_explicit(&s_rx_asrc_generation, memory_order_relaxed)) {
        const uint32_t available_frames = widac_frame_ring_used(&s_rx_ring);
#ifdef WIDAC_RX_CLOCK_V2
        widac_clock_ring_epoch(&s_rx_ring, &s_rx_ring_epoch, generation);
#else
        widac_frame_ring_discard_queued(&s_rx_ring);
#endif
        const uint32_t remaining_frames = widac_frame_ring_used(&s_rx_ring);
        rx_asrc_reset();
        atomic_store_explicit(&s_rx_asrc_generation, generation, memory_order_release);
        RX_RING_EXIT();
        atomic_store_explicit(&s_asrc_correction_ppm, 0, memory_order_relaxed);
        memset(buffer, 0, length);
        *bytes_read = length;
        add_counter(&s_stats.rx_usb_underflow, frames);
        record_rx_ring_level(remaining_frames);
        record_rx_callback(callback_started_us, frames, available_frames, frames, 2u);
        record_rx_session_reset_silence(frames);
        return ESP_OK;
    }
    if (!atomic_load_explicit(&s_rx_stream_active, memory_order_relaxed)) {
        RX_RING_EXIT();
        memset(buffer, 0, length);
        *bytes_read = length;
        return ESP_OK;
    }
    const uint32_t stream_generation = atomic_load_explicit(&s_rx_stream_generation,
                                                             memory_order_relaxed);
    uint32_t underflow = 0;
    uint32_t available_frames;
    uint32_t remaining_frames;
    uint32_t underflow_ring_read_index = 0;
    uint32_t underflow_ring_write_index = 0;
    uint64_t underflow_asrc_phase_q16 = 0;
    int32_t underflow_asrc_correction_ppm = 0;
    uint32_t stream_prefill_trimmed_frames = 0;
    bool stream_generation_changed = false;
    if (stream_generation != atomic_load_explicit(&s_rx_asrc_stream_generation,
                                                   memory_order_relaxed)) {
        /* Keep the active ASRC target, not the larger idle-only reserve. Otherwise the
         * first callbacks chase that reserve at an accelerated ratio, shifting pitch.
         * Trim, reset and the first ASRC read share one lock so an arriving packet cannot
         * alter the measured start occupancy between those operations. */
        const uint32_t before_trim_frames = widac_frame_ring_used(&s_rx_ring);
        widac_frame_ring_keep_latest(&s_rx_ring, WIDAC_RX_ASRC_TARGET_FRAMES);
        const uint32_t after_trim_frames = widac_frame_ring_used(&s_rx_ring);
        stream_prefill_trimmed_frames = before_trim_frames - after_trim_frames;
        stream_generation_changed = true;
        rx_asrc_reset();
        atomic_store_explicit(&s_asrc_correction_ppm, 0, memory_order_relaxed);
        atomic_store_explicit(&s_rx_asrc_stream_generation, stream_generation, memory_order_release);
    }
    available_frames = widac_frame_ring_used(&s_rx_ring);
    const bool waiting_for_asrc_prefill = !s_rx_asrc.primed &&
        available_frames < WIDAC_RX_ASRC_TARGET_FRAMES;
#if WIDAC_RX_ADAPTIVE_ASRC
    int32_t rate_ppm = 0;
    bool rate_valid = false;
    bool disturbed = false;
#if WIDAC_RX_RATE_ESTIMATOR
    rate_valid = callback_rate_valid && callback_rate_generation ==
        atomic_load_explicit(&s_rx_observer_generation, memory_order_acquire);
    rate_ppm = callback_rate_ppm;
#endif
#if WIDAC_RX_ADAPTIVE_JITTER
    disturbed = !atomic_load_explicit(&s_rx_transport_healthy, memory_order_acquire);
#endif
    widac_adaptive_asrc_set_rate(&s_rx_adaptive_asrc, rate_ppm, rate_valid, disturbed);
#endif
    const uint32_t delivered = WIDAC_RX_READ_ASRC(&s_rx_ring, &s_rx_asrc,
        (int16_t *)buffer, frames, WIDAC_RX_ASRC_TARGET_FRAMES, &underflow);
    remaining_frames = widac_frame_ring_used(&s_rx_ring);
    if (underflow != 0 && !waiting_for_asrc_prefill) {
        /* Capture the consumer/ring state in its owning critical section. Jitter
         * state is sampled later, after this lock is released. */
        underflow_ring_read_index = atomic_load_explicit(&s_rx_ring.read_frame,
                                                          memory_order_relaxed);
        underflow_ring_write_index = atomic_load_explicit(&s_rx_ring.write_frame,
                                                           memory_order_relaxed);
        underflow_asrc_phase_q16 = s_rx_asrc.phase_q16;
        underflow_asrc_correction_ppm = s_rx_asrc.correction_ppm;
    }
    if (stream_generation_changed) {
        add_counter(&s_rx_stream_prefill_trimmed_frames, stream_prefill_trimmed_frames);
        atomic_store_explicit(&s_rx_stream_start_available_frames, available_frames,
                              memory_order_relaxed);
        atomic_store_explicit(&s_rx_stream_start_correction_ppm, s_rx_asrc.correction_ppm,
                              memory_order_relaxed);
    }
    RX_RING_EXIT();
    record_rx_ring_level(remaining_frames);
    atomic_store_explicit(&s_asrc_correction_ppm, s_rx_asrc.correction_ppm, memory_order_relaxed);
    if (underflow != 0) {
        add_counter(&s_stats.rx_usb_underflow, underflow);
        record_rx_underflow_class(waiting_for_asrc_prefill, underflow);
    }
    record_rx_callback(callback_started_us, frames, available_frames, underflow,
                       underflow != 0 ? (waiting_for_asrc_prefill ? 3u : 1u) : 0u);
    if (underflow != 0 && !waiting_for_asrc_prefill) {
        record_rx_hard_underflow_trace(underflow, available_frames, frames,
            underflow_ring_read_index, underflow_ring_write_index,
            underflow_asrc_phase_q16, underflow_asrc_correction_ppm);
    }
    *bytes_read = length;
    if (invalid != 0 || delivered < frames) {
        /* Preserve the complete callback format; any unaligned tail is silence. */
        const size_t aligned = (size_t)frames * WIDAC_FRAME_BYTES;
        if (aligned < length) {
            memset(buffer + aligned, 0, length - aligned);
        }
    }
    return ESP_OK;
#endif
}

static void set_mute(uint32_t mute, void *context)
{
    (void)context;
    atomic_store_explicit(&s_tx_muted, mute != 0, memory_order_release);
}

static void set_volume(uint32_t volume, void *context)
{
    (void)context;
    if (volume > 100) volume = 100;
    const float db = -50.0f + ((float)volume * 0.5f);
    const uint32_t gain = volume >= 100 ? UINT32_C(65536) :
        (uint32_t)(65536.0f * powf(10.0f, db / 20.0f) + 0.5f);
    atomic_store_explicit(&s_tx_gain_q16, gain, memory_order_release);
}

static void set_stream_state(uac_stream_direction_t direction, bool active, void *context)
{
    (void)context;
#if WIDAC_DUPLEX_EXPERIMENT
    widac_reverse_audio_stream_changed(direction == UAC_STREAM_CAPTURE, active);
#endif
#if WIDAC_ROLE_TX
    if (direction == UAC_STREAM_PLAYBACK) {
        bool previous = atomic_exchange_explicit(&s_tx_stream_active, active, memory_order_acq_rel);
        if (previous != active) {
            atomic_store_explicit(&s_last_tx_callback_ms, 0, memory_order_release);
            atomic_fetch_add_explicit(&s_tx_session_generation, 1, memory_order_acq_rel);
        }
    }
#else
    if (direction == UAC_STREAM_CAPTURE) {
        RX_RING_ENTER();
        const bool previous = atomic_load_explicit(&s_rx_stream_active, memory_order_relaxed);
        if (previous != active) {
#if WIDAC_RX_RATE_ESTIMATOR
            rx_rate_invalidate();
#endif
            atomic_store_explicit(&s_rx_stream_active, active, memory_order_release);
            if (active) {
                atomic_fetch_add_explicit(&s_rx_stream_generation, 1, memory_order_acq_rel);
            }
        }
        RX_RING_EXIT();
    }
#endif
}

static void wifi_event(void *context, esp_event_base_t base, int32_t id, void *data)
{
    (void)context;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        add_counter(&s_wifi_leave_events, 1);
        atomic_store_explicit(&s_wifi_connected, false, memory_order_release);
#if WIDAC_DUPLEX_EXPERIMENT
        widac_reverse_audio_peer_changed();
#endif
#if WIDAC_RX_LIFECYCLE && !WIDAC_ROLE_TX
        /* Session invalidation and queue discard share the pop's owning lock.
         * Keep lifetime diagnostics; an old queued packet cannot acquire the
         * new ring epoch after disconnect. */
        portENTER_CRITICAL(&s_jitter_lock);
#if WIDAC_RX_ADAPTIVE_JITTER
        widac_adaptive_playout_reset(&s_adaptive_playout, &s_jitter,
            (uint64_t)esp_timer_get_time());
        atomic_store_explicit(&s_rx_transport_healthy, false, memory_order_release);
#else
        for (unsigned i = 0; i < WIDAC_JITTER_SLOTS; ++i) s_jitter.slots[i].valid = false;
        s_jitter.queued = 0;
        s_jitter.primed = false;
        s_jitter.have_session = false;
#endif
        atomic_fetch_add_explicit(&s_rx_reset_generation, 1, memory_order_acq_rel);
        portEXIT_CRITICAL(&s_jitter_lock);
#else
        atomic_fetch_add_explicit(&s_rx_reset_generation, 1, memory_order_acq_rel);
#endif
#if WIDAC_RX_RATE_ESTIMATOR
        rx_rate_invalidate();
#endif
        ESP_LOGW(TAG, "Wi-Fi station disconnected; reconnecting");
        (void)esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        add_counter(&s_wifi_join_events, 1);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = (const ip_event_got_ip_t *)data;
        atomic_store_explicit(&s_wifi_connected, true, memory_order_release);
#if WIDAC_DUPLEX_EXPERIMENT
        widac_reverse_audio_peer_changed();
#endif
        ESP_LOGI(TAG, "Wi-Fi station address " IPSTR, IP2STR(&event->ip_info.ip));
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
#if WIDAC_ROLE_TX
        add_counter(&s_wifi_leave_events, 1);
        atomic_store_explicit(&s_wifi_connected, false, memory_order_release);
#if WIDAC_DUPLEX_EXPERIMENT
        widac_reverse_audio_peer_changed();
#endif
        atomic_fetch_add_explicit(&s_tx_session_generation, 1, memory_order_acq_rel);
        add_counter(&s_tx_ap_leave_events, 1);
#endif
        ESP_LOGW(TAG, "Wi-Fi audio receiver left the source AP");
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
#if WIDAC_ROLE_TX
        add_counter(&s_wifi_join_events, 1);
        atomic_store_explicit(&s_wifi_connected, true, memory_order_release);
#if WIDAC_DUPLEX_EXPERIMENT
        widac_reverse_audio_peer_changed();
#endif
        atomic_fetch_add_explicit(&s_tx_session_generation, 1, memory_order_acq_rel);
        add_counter(&s_tx_ap_join_events, 1);
#endif
        ESP_LOGI(TAG, "Wi-Fi audio receiver joined the source AP");
    }
}

static void start_wifi(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL));
    wifi_init_config_t wifi_init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wifi_init));
    /* Real-time audio favors bounded packet delay over modem-sleep power saving. */
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    if (strcmp(WIDAC_WIFI_COUNTRY_CODE, "01") != 0) {
        /* A station must allow the configured AP channel before it can associate. */
        ESP_ERROR_CHECK(esp_wifi_set_country_code(WIDAC_WIFI_COUNTRY_CODE, false));
        ESP_LOGI(TAG, "Wi-Fi regulatory country configured for this build: %s", WIDAC_WIFI_COUNTRY_CODE);
    }
#if WIDAC_ROLE_TX
#if WIDAC_AP_CHANNEL == 13
        ESP_LOGI(TAG, "Channel-13 AP selected under country profile %s", WIDAC_WIFI_COUNTRY_CODE);
#endif
    s_wifi_netif = esp_netif_create_default_wifi_ap();
    ESP_ERROR_CHECK(s_wifi_netif == NULL ? ESP_FAIL : ESP_OK);
    wifi_config_t config = {0};
    memcpy(config.ap.ssid, WIDAC_SSID, sizeof(WIDAC_SSID) - 1);
    memcpy(config.ap.password, WIDAC_PASSWORD, sizeof(WIDAC_PASSWORD) - 1);
    config.ap.ssid_len = sizeof(WIDAC_SSID) - 1;
    config.ap.channel = WIDAC_AP_CHANNEL;
    config.ap.max_connection = 1;
    config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    config.ap.pmf_cfg.required = false;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &config));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "SoftAP %s started, waiting for a UDP audio receiver", WIDAC_SSID);
#else
    s_wifi_netif = esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(s_wifi_netif == NULL ? ESP_FAIL : ESP_OK);
    ESP_ERROR_CHECK(esp_netif_dhcpc_stop(s_wifi_netif));
    esp_netif_ip_info_t ip = {0};
    IP4_ADDR(&ip.ip, 192, 168, 4, 2);
    IP4_ADDR(&ip.gw, 192, 168, 4, 1);
    IP4_ADDR(&ip.netmask, 255, 255, 255, 0);
    ESP_ERROR_CHECK(esp_netif_set_ip_info(s_wifi_netif, &ip));
    wifi_config_t config = {0};
    memcpy(config.sta.ssid, WIDAC_SSID, sizeof(WIDAC_SSID) - 1);
    memcpy(config.sta.password, WIDAC_PASSWORD, sizeof(WIDAC_PASSWORD) - 1);
    config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    config.sta.pmf_cfg.capable = true;
    config.sta.pmf_cfg.required = false;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_connect());
    ESP_LOGI(TAG, "Joining source AP %s at fixed 192.168.4.2", WIDAC_SSID);
#endif
}

static uint32_t mac_hash32(const uint8_t mac[6])
{
    uint32_t hash = UINT32_C(2166136261);
    for (size_t i = 0; i < 6; ++i) {
        hash ^= mac[i];
        hash *= UINT32_C(16777619);
    }
    return hash;
}

static void wifi_diagnostics_task(void *context)
{
    (void)context;
    for (;;) {
        widac_wifi_diagnostics_report_t report = {0};
        report.version = WIDAC_WIFI_DIAGNOSTICS_VERSION;
        report.role = WIDAC_ROLE_TX ? 1u : 2u;
        report.mode = WIDAC_ROLE_TX ? 1u : 2u;
        report.sample_period_ms = WIDAC_WIFI_DIAGNOSTICS_SAMPLE_MS;

        wifi_mode_t mode = WIFI_MODE_NULL;
        if (esp_wifi_get_mode(&mode) == ESP_OK) {
            report.mode = mode == WIFI_MODE_AP ? 1u : mode == WIFI_MODE_STA ? 2u : 0u;
        }
        uint8_t primary_channel = 0;
        wifi_second_chan_t secondary_channel = WIFI_SECOND_CHAN_NONE;
        if (esp_wifi_get_channel(&primary_channel, &secondary_channel) == ESP_OK) {
            report.channel = primary_channel;
        }

        uint8_t mac[6] = {0};
#if WIDAC_ROLE_TX
        wifi_sta_list_t stations = {0};
        if (esp_wifi_ap_get_sta_list(&stations) == ESP_OK) {
            report.ap_client_count = stations.num;
            if (stations.num > 0) {
                report.flags |= WIDAC_WIFI_FLAG_LINK_UP;
                wifi_sta_mac_ip_list_t stations_with_ip = {0};
                if (esp_wifi_ap_get_sta_list_with_ip(&stations, &stations_with_ip) == ESP_OK) {
                    const uint32_t intended_sink_ip = inet_addr("192.168.4.2");
                    int count = stations_with_ip.num < stations.num ? stations_with_ip.num : stations.num;
                    for (int i = 0; i < count; ++i) {
                        if (stations_with_ip.sta[i].ip.addr == intended_sink_ip) {
                            report.flags |= WIDAC_WIFI_FLAG_STATION_HASH;
                            report.rssi_dbm = stations.sta[i].rssi;
                            report.station_mac_hash32 = mac_hash32(stations_with_ip.sta[i].mac);
                            break;
                        }
                    }
                }
            }
        }
        if (esp_wifi_get_mac(WIFI_IF_AP, mac) == ESP_OK) {
            report.ap_bssid_hash32 = mac_hash32(mac);
            report.flags |= WIDAC_WIFI_FLAG_BSSID_HASH;
        }
        report.peer_ipv4 = ntohl(inet_addr("192.168.4.2"));
        report.peer_udp_port = WIDAC_UDP_PORT;
        report.flags |= WIDAC_WIFI_FLAG_PEER_IPV4;
#else
        wifi_ap_record_t ap = {0};
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            report.flags |= WIDAC_WIFI_FLAG_LINK_UP | WIDAC_WIFI_FLAG_BSSID_HASH;
            report.channel = ap.primary;
            report.rssi_dbm = ap.rssi;
            report.ap_bssid_hash32 = mac_hash32(ap.bssid);
        }
        if (esp_wifi_get_mac(WIFI_IF_STA, mac) == ESP_OK) {
            report.station_mac_hash32 = mac_hash32(mac);
            report.flags |= WIDAC_WIFI_FLAG_STATION_HASH;
        }
        report.peer_ipv4 = atomic_load_explicit(&s_udp_peer_ipv4, memory_order_relaxed);
        report.peer_udp_port = (uint16_t)atomic_load_explicit(&s_udp_peer_port, memory_order_relaxed);
        if (report.peer_ipv4 != 0) report.flags |= WIDAC_WIFI_FLAG_PEER_IPV4;
#endif

        if (s_wifi_netif != NULL) {
            esp_netif_ip_info_t ip_info = {0};
            if (esp_netif_get_ip_info(s_wifi_netif, &ip_info) == ESP_OK && ip_info.ip.addr != 0) {
                report.local_ipv4 = ntohl(ip_info.ip.addr);
                report.flags |= WIDAC_WIFI_FLAG_LOCAL_IP;
            }
        }
        if (atomic_load_explicit(&s_udp_socket_ready, memory_order_relaxed)) {
            report.flags |= WIDAC_WIFI_FLAG_SOCKET_READY;
        }
        report.local_udp_port = (uint16_t)atomic_load_explicit(&s_udp_local_port, memory_order_relaxed);
        report.last_udp_event_ms = atomic_load_explicit(&s_last_udp_event_ms, memory_order_relaxed);
        report.udp_worker_heartbeat_ms = atomic_load_explicit(&s_udp_worker_heartbeat_ms, memory_order_relaxed);
        report.wifi_join_events = atomic_load_explicit(&s_wifi_join_events, memory_order_relaxed);
        report.wifi_leave_events = atomic_load_explicit(&s_wifi_leave_events, memory_order_relaxed);
        report.socket_errors = atomic_load_explicit(&s_socket_errors, memory_order_relaxed);
        report.last_socket_errno = atomic_load_explicit(&s_last_socket_errno, memory_order_relaxed);

        portENTER_CRITICAL(&s_wifi_diagnostics_lock);
        s_wifi_diagnostics = report;
        portEXIT_CRITICAL(&s_wifi_diagnostics_lock);
        vTaskDelay(pdMS_TO_TICKS(WIDAC_WIFI_DIAGNOSTICS_SAMPLE_MS));
    }
}

#if WIDAC_ROLE_TX
static void sender_task(void *context)
{
    (void)context;
    int fd = -1;
    struct sockaddr_in destination = {0};
    destination.sin_family = AF_INET;
    destination.sin_port = htons(WIDAC_UDP_PORT);
    destination.sin_addr.s_addr = inet_addr("192.168.4.2");
    while (fd < 0) {
        fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (fd < 0) {
            const uint32_t socket_errno = (uint32_t)errno;
            add_counter(&s_socket_errors, 1);
            atomic_store_explicit(&s_last_socket_errno, socket_errno, memory_order_relaxed);
            ESP_LOGE(TAG, "UDP source socket failed errno=%d", errno);
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
    atomic_store_explicit(&s_udp_socket_ready, true, memory_order_release);
    atomic_store_explicit(&s_udp_peer_ipv4, ntohl(destination.sin_addr.s_addr), memory_order_relaxed);
    atomic_store_explicit(&s_udp_peer_port, WIDAC_UDP_PORT, memory_order_relaxed);
    struct timeval timeout = {.tv_sec = 0, .tv_usec = 5000};
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

    static uint8_t wire[WIDAC_PACKET_BYTES];
    static uint8_t pcm[WIDAC_PACKET_PCM_BYTES];
    static int16_t packet_samples[WIDAC_PACKET_FRAMES * WIDAC_CHANNELS];
    uint32_t sequence = 0;
    uint64_t first_frame = 0;
    uint32_t session = esp_random();
    uint32_t session_generation = atomic_load_explicit(&s_tx_session_generation, memory_order_acquire);
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(WIDAC_UDP_PERIOD_MS));
        atomic_store_explicit(&s_udp_worker_heartbeat_ms,
            (uint32_t)((uint64_t)esp_timer_get_time() / 1000u), memory_order_relaxed);
        uint32_t current_generation = atomic_load_explicit(&s_tx_session_generation, memory_order_acquire);
        if (current_generation != session_generation) {
            session_generation = current_generation;
            session = esp_random();
            sequence = 0;
            first_frame = 0;
            widac_frame_ring_discard_queued(&s_tx_ring);
            memset(&s_tx_asrc, 0, sizeof(s_tx_asrc));
            memset(packet_samples, 0, sizeof(packet_samples));
            atomic_store_explicit(&s_asrc_correction_ppm, 0, memory_order_relaxed);
        }
        if (!atomic_load_explicit(&s_wifi_connected, memory_order_acquire)) {
            /* Do not count missing peers as send failures or retain stale PCM. */
            widac_frame_ring_discard_queued(&s_tx_ring);
            memset(&s_tx_asrc, 0, sizeof(s_tx_asrc));
            memset(packet_samples, 0, sizeof(packet_samples));
            atomic_store_explicit(&s_asrc_correction_ppm, 0, memory_order_relaxed);
            continue;
        }
        const uint32_t last_callback = atomic_load_explicit(&s_last_tx_callback_ms, memory_order_acquire);
        const uint32_t now_ms = (uint32_t)((uint64_t)esp_timer_get_time() / 1000u);
        const bool stream_active = atomic_load_explicit(&s_tx_stream_active, memory_order_acquire) &&
            last_callback != 0 && now_ms - last_callback <= 100u;
        if (!stream_active) {
            /* The sender owns the read index; drop stale PCM before a later stream start. */
            widac_frame_ring_discard_queued(&s_tx_ring);
            memset(&s_tx_asrc, 0, sizeof(s_tx_asrc));
            memset(packet_samples, 0, sizeof(packet_samples));
            atomic_store_explicit(&s_asrc_correction_ppm, 0, memory_order_relaxed);
        } else {
            const bool was_primed = s_tx_asrc.primed;
            uint32_t underflow = 0;
            (void)widac_frame_ring_read_asrc(&s_tx_ring, &s_tx_asrc, packet_samples,
                WIDAC_PACKET_FRAMES, WIDAC_TX_ASRC_TARGET_FRAMES, &underflow);
            atomic_store_explicit(&s_asrc_correction_ppm, s_tx_asrc.correction_ppm,
                                  memory_order_relaxed);
            if (was_primed && underflow != 0) {
                add_counter(&s_stats.tx_source_underflow, underflow);
            }
        }
        memcpy(pcm, packet_samples, sizeof(pcm));
        size_t wire_bytes = widac_packet_encode(wire, sizeof(wire), session, sequence,
            first_frame, (uint64_t)esp_timer_get_time(), pcm, WIDAC_PACKET_FRAMES);
        if (wire_bytes == WIDAC_PACKET_BYTES) {
            int sent = sendto(fd, wire, wire_bytes, 0,
                (const struct sockaddr *)&destination, sizeof(destination));
            if (sent == (int)wire_bytes) {
                add_counter(&s_stats.tx_datagrams, 1);
                const uint32_t sent_at_ms = (uint32_t)((uint64_t)esp_timer_get_time() / 1000u);
                atomic_store_explicit(&s_last_udp_event_ms, sent_at_ms, memory_order_relaxed);
                if (atomic_load_explicit(&s_udp_local_port, memory_order_relaxed) == 0) {
                    struct sockaddr_in local = {0};
                    socklen_t local_length = sizeof(local);
                    if (getsockname(fd, (struct sockaddr *)&local, &local_length) == 0) {
                        atomic_store_explicit(&s_udp_local_port, ntohs(local.sin_port),
                                              memory_order_relaxed);
                    }
                }
            } else {
                add_counter(&s_stats.tx_send_errors, 1);
                const int send_errno = errno;
                atomic_store_explicit(&s_tx_last_send_errno, (uint32_t)send_errno,
                                      memory_order_relaxed);
                add_counter(&s_socket_errors, 1);
                atomic_store_explicit(&s_last_socket_errno, (uint32_t)send_errno,
                                      memory_order_relaxed);
                if (send_errno == EAGAIN
#if defined(EWOULDBLOCK) && EWOULDBLOCK != EAGAIN
                    || send_errno == EWOULDBLOCK
#endif
                ) {
                    add_counter(&s_tx_send_would_block, 1);
                } else if (send_errno == ENOBUFS) {
                    add_counter(&s_tx_send_no_buffer, 1);
                } else {
                    add_counter(&s_tx_send_other_errors, 1);
                }
            }
        }
        sequence++;
        first_frame += WIDAC_PACKET_FRAMES;
    }
}
#endif

#if !WIDAC_ROLE_TX
static void receiver_task(void *context)
{
    (void)context;
    int fd = -1;
    struct sockaddr_in local = {0};
    local.sin_family = AF_INET;
    local.sin_port = htons(WIDAC_UDP_PORT);
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    while (fd < 0) {
        fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (fd < 0) {
            const uint32_t socket_errno = (uint32_t)errno;
            add_counter(&s_socket_errors, 1);
            atomic_store_explicit(&s_last_socket_errno, socket_errno, memory_order_relaxed);
            ESP_LOGE(TAG, "UDP receiver socket failed errno=%d", errno);
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
    struct timeval timeout = {.tv_sec = 0, .tv_usec = 100000};
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    if (bind(fd, (const struct sockaddr *)&local, sizeof(local)) != 0) {
        const uint32_t socket_errno = (uint32_t)errno;
        add_counter(&s_socket_errors, 1);
        atomic_store_explicit(&s_last_socket_errno, socket_errno, memory_order_relaxed);
        ESP_LOGE(TAG, "UDP bind failed errno=%d", errno);
        vTaskDelete(NULL);
    }
    atomic_store_explicit(&s_udp_socket_ready, true, memory_order_release);
    atomic_store_explicit(&s_udp_local_port, WIDAC_UDP_PORT, memory_order_relaxed);
    static uint8_t wire[WIDAC_PACKET_BYTES + 1];
    for (;;) {
        struct sockaddr_in peer = {0};
        socklen_t peer_length = sizeof(peer);
        int received = recvfrom(fd, wire, sizeof(wire), 0,
            (struct sockaddr *)&peer, &peer_length);
        atomic_store_explicit(&s_udp_worker_heartbeat_ms,
            (uint32_t)((uint64_t)esp_timer_get_time() / 1000u), memory_order_relaxed);
        if (received < 0) {
            const int receive_errno = errno;
            if (receive_errno != EAGAIN && receive_errno != EWOULDBLOCK) {
                add_counter(&s_socket_errors, 1);
                atomic_store_explicit(&s_last_socket_errno, (uint32_t)receive_errno,
                                      memory_order_relaxed);
            }
            continue;
        }
        const uint64_t received_at_us64 = (uint64_t)esp_timer_get_time();
        const uint32_t received_at_us = (uint32_t)received_at_us64;
        const uint32_t previous_packet_us = atomic_exchange_explicit(
            &s_rx_last_packet_time_us, received_at_us, memory_order_relaxed);
        if (previous_packet_us != 0) {
            const uint32_t interarrival_us = received_at_us - previous_packet_us;
            atomic_store_explicit(&s_rx_packet_last_interarrival_us, interarrival_us,
                                  memory_order_relaxed);
            update_max_counter(&s_rx_packet_max_interarrival_us, interarrival_us);
        }
        const uint32_t received_at_ms =
            (uint32_t)(received_at_us64 / UINT64_C(1000));
        atomic_store_explicit(&s_last_udp_event_ms, received_at_ms, memory_order_relaxed);
        atomic_store_explicit(&s_udp_peer_ipv4, ntohl(peer.sin_addr.s_addr), memory_order_relaxed);
        atomic_store_explicit(&s_udp_peer_port, ntohs(peer.sin_port), memory_order_relaxed);
        add_counter(&s_stats.rx_datagrams, 1);
        widac_packet_view_t packet;
        if (!widac_packet_decode(wire, (size_t)received, &packet)) {
            add_counter(&s_stats.rx_bad_datagrams, 1);
            continue;
        }
        portENTER_CRITICAL(&s_jitter_lock);
        const bool had_session = s_jitter.have_session;
        const uint32_t previous_session = s_jitter.session_id;
#if WIDAC_RX_ADAPTIVE_JITTER
        const bool accepted = widac_adaptive_playout_push(&s_adaptive_playout,
            &s_jitter, &packet, received_at_us64);
        atomic_store_explicit(&s_rx_transport_healthy,
            widac_adaptive_playout_healthy(&s_adaptive_playout), memory_order_release);
#else
        const bool accepted = widac_jitter_push(&s_jitter, &packet);
#endif
        /* The opt-in retired-session guard can reject an incoming session.
         * Only a real accepted window transition may invalidate the ring. */
        const bool new_session = accepted && had_session &&
            s_jitter.session_id != previous_session;
        record_rx_jitter_level(s_jitter.queued);
#ifdef WIDAC_RX_CLOCK_V2
        /* Publish the session epoch in the same jitter critical section as
         * the new window. A pop cannot observe the new session with the old epoch. */
        if (new_session) {
            atomic_fetch_add_explicit(&s_rx_reset_generation, 1, memory_order_acq_rel);
        }
#endif
        portEXIT_CRITICAL(&s_jitter_lock);
#ifndef WIDAC_RX_CLOCK_V2
        if (new_session) {
            atomic_fetch_add_explicit(&s_rx_reset_generation, 1, memory_order_acq_rel);
        }
#endif
#if WIDAC_RX_RATE_ESTIMATOR
        if (new_session) rx_rate_invalidate();
        if (accepted) {
            uint64_t output_frontier;
            portENTER_CRITICAL(&s_rx_frontier_lock);
            output_frontier = s_rx_output_frontier;
#if WIDAC_RX_OBSERVER_PHASE
            const uint64_t output_event_us = s_rx_output_event_us;
#endif
            const uint32_t observer_generation = atomic_load_explicit(
                &s_rx_observer_generation, memory_order_relaxed);
            portEXIT_CRITICAL(&s_rx_frontier_lock);
            const bool eligible = atomic_load_explicit(&s_rx_stream_active,
                memory_order_acquire);
#if WIDAC_RX_OBSERVER_PHASE
            (void)widac_rate_observer_update_phase(&s_rate_observer,
                packet.first_frame + packet.frames, packet.sender_time_us,
                received_at_us64, output_frontier, output_event_us,
                observer_generation, eligible && output_event_us != 0);
#else
            (void)widac_rate_observer_update(&s_rate_observer,
                packet.first_frame + packet.frames, packet.sender_time_us,
                received_at_us64, output_frontier, observer_generation, eligible);
#endif
            /* Regression is outside both ring and jitter locks. A lifecycle
             * transition while fitting must not publish the old estimate. */
            portENTER_CRITICAL(&s_rx_frontier_lock);
            if (observer_generation == atomic_load_explicit(
                    &s_rx_observer_generation, memory_order_acquire)) {
                atomic_store_explicit(&s_rx_observer_ppm,
                    s_rate_observer.estimate_ppm, memory_order_relaxed);
                atomic_store_explicit(&s_rx_observer_valid,
                    s_rate_observer.valid && eligible, memory_order_release);
            }
            portEXIT_CRITICAL(&s_rx_frontier_lock);
        }
#endif
        if (accepted) {
            portENTER_CRITICAL(&s_rx_last_accepted_packet_time_lock);
            s_rx_last_accepted_packet_time_us = received_at_us64;
            portEXIT_CRITICAL(&s_rx_last_accepted_packet_time_lock);
            add_counter(&s_stats.rx_accepted, 1);
        }
    }
}

static void playout_task(void *context)
{
    (void)context;
    static uint8_t pcm[WIDAC_PACKET_PCM_BYTES];
    static int16_t samples[WIDAC_PACKET_FRAMES * 2u];
    widac_playout_info_t info;
#ifndef WIDAC_RX_CLOCK_V2
    uint32_t observed_generation = UINT32_MAX;
#endif
    uint32_t previous_iteration_us = 0;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(WIDAC_UDP_PERIOD_MS));
        const uint32_t iteration_started_us = (uint32_t)esp_timer_get_time();
        if (previous_iteration_us != 0) {
            const uint32_t interval_us = iteration_started_us - previous_iteration_us;
            atomic_store_explicit(&s_rx_playout_last_interval_us, interval_us,
                                  memory_order_relaxed);
            update_max_counter(&s_rx_playout_max_interval_us, interval_us);
        }
        previous_iteration_us = iteration_started_us;
#ifdef WIDAC_RX_CLOCK_V2
        /* Keep ring and jitter locks disjoint. The ring snapshot is conservative
         * for catch-up because only this task produces ring frames. */
        RX_RING_ENTER();
        const uint32_t generation = atomic_load_explicit(&s_rx_reset_generation, memory_order_acquire);
        widac_clock_ring_epoch(&s_rx_ring, &s_rx_ring_epoch, generation);
        const uint32_t used = widac_frame_ring_used(&s_rx_ring);
        RX_RING_EXIT();
        portENTER_CRITICAL(&s_jitter_lock);
#if WIDAC_RX_ADAPTIVE_JITTER
        const unsigned budget = widac_adaptive_playout_budget(&s_adaptive_playout,
            &s_jitter, used, WIDAC_RX_ASRC_TARGET_FRAMES,
            (uint64_t)esp_timer_get_time());
        atomic_store_explicit(&s_rx_transport_healthy,
            widac_adaptive_playout_healthy(&s_adaptive_playout), memory_order_release);
#else
        const unsigned budget = widac_clock_playout_budget(s_jitter.primed,
            s_jitter.queued, used, WIDAC_RX_ASRC_TARGET_FRAMES);
#endif
        portEXIT_CRITICAL(&s_jitter_lock);
        if (budget == 0) add_counter(&s_rx_clock_hold_budgets, 1);
        if (budget == 2) add_counter(&s_rx_clock_extra_budgets, 1);
        uint8_t result = 0;
        for (unsigned n = 0; n < budget; ++n) {
            portENTER_CRITICAL(&s_jitter_lock);
            const uint32_t packet_generation = atomic_load_explicit(
                &s_rx_reset_generation, memory_order_acquire);
#if WIDAC_RX_ADAPTIVE_JITTER
            const bool ready = widac_adaptive_playout_pop(&s_adaptive_playout,
                &s_jitter, pcm, &info, (uint64_t)esp_timer_get_time());
            /* A generated gap changes transport health during pop itself. */
            atomic_store_explicit(&s_rx_transport_healthy,
                widac_adaptive_playout_healthy(&s_adaptive_playout), memory_order_release);
#else
            const bool ready = widac_jitter_pop(&s_jitter, pcm, &info);
#endif
            record_rx_jitter_level(s_jitter.queued);
            portEXIT_CRITICAL(&s_jitter_lock);
            if (!ready) break;
            memcpy(samples, pcm, sizeof(samples));
#if WIDAC_RX_PACKET_RECOVERY
            /* Missing packets remain missing in jitter diagnostics. Synthesis
             * happens before ring admission; ASRC hard-underflow stays literal
             * zero. This state is not shared with the microphone callback. */
            widac_packet_recovery_apply(&s_packet_recovery, samples,
                WIDAC_PACKET_FRAMES, info.concealed, packet_generation);
            atomic_store_explicit(&s_packet_recovery_missing,
                (uint32_t)s_packet_recovery.unavailable_frames, memory_order_relaxed);
            atomic_store_explicit(&s_packet_recovery_concealed,
                (uint32_t)s_packet_recovery.concealed_frames, memory_order_relaxed);
            atomic_store_explicit(&s_packet_recovery_hard_zero,
                (uint32_t)s_packet_recovery.hard_zero_frames, memory_order_relaxed);
            atomic_store_explicit(&s_packet_recovery_modified,
                (uint32_t)s_packet_recovery.recovery_modified_frames, memory_order_relaxed);
#endif
            RX_RING_ENTER();
            const uint32_t current_generation = atomic_load_explicit(
                &s_rx_reset_generation, memory_order_acquire);
            if (packet_generation != current_generation) {
                RX_RING_EXIT();
                add_counter(&s_stats.rx_ring_dropped, WIDAC_PACKET_FRAMES);
                add_counter(&s_rx_clock_stale_frames, WIDAC_PACKET_FRAMES);
                break;
            }
            widac_clock_ring_epoch(&s_rx_ring, &s_rx_ring_epoch, current_generation);
            const bool stream_active = atomic_load_explicit(&s_rx_stream_active, memory_order_acquire);
            const uint32_t last_capture = atomic_load_explicit(&s_last_rx_capture_ms, memory_order_acquire);
            const uint32_t now_ms = (uint32_t)((uint64_t)esp_timer_get_time() / 1000u);
            const bool capture_current = last_capture != 0 && now_ms - last_capture <= 100u;
            const uint32_t accepted = widac_frame_ring_write(&s_rx_ring, samples, WIDAC_PACKET_FRAMES);
            if (!stream_active || !capture_current) {
                widac_frame_ring_keep_latest(&s_rx_ring, WIDAC_RX_PREFILL_FRAMES);
            }
            record_rx_ring_level(widac_frame_ring_used(&s_rx_ring));
            RX_RING_EXIT();
            if (accepted < WIDAC_PACKET_FRAMES) {
                add_counter(&s_stats.rx_ring_dropped, WIDAC_PACKET_FRAMES - accepted);
            }
            result = info.concealed ? 2u : 1u;
        }
        atomic_store_explicit(&s_rx_last_playout_result, result, memory_order_relaxed);
#else
        uint32_t generation = atomic_load_explicit(&s_rx_reset_generation, memory_order_acquire);
        if (generation != observed_generation) {
            RX_RING_ENTER();
            widac_frame_ring_discard_produced(&s_rx_ring);
            record_rx_ring_level(widac_frame_ring_used(&s_rx_ring));
            RX_RING_EXIT();
            observed_generation = generation;
        }
        bool ready;
        portENTER_CRITICAL(&s_jitter_lock);
        ready = widac_jitter_pop(&s_jitter, pcm, &info);
        record_rx_jitter_level(s_jitter.queued);
        portEXIT_CRITICAL(&s_jitter_lock);
        if (!ready) {
            atomic_store_explicit(&s_rx_last_playout_result, 0, memory_order_relaxed);
            const uint32_t work_us = (uint32_t)esp_timer_get_time() - iteration_started_us;
            atomic_store_explicit(&s_rx_playout_last_work_us, work_us, memory_order_relaxed);
            update_max_counter(&s_rx_playout_max_work_us, work_us);
            continue;
        }
        atomic_store_explicit(&s_rx_last_playout_result, info.concealed ? 2u : 1u,
                              memory_order_relaxed);
        const bool stream_active = atomic_load_explicit(&s_rx_stream_active, memory_order_acquire);
        const uint32_t last_capture = atomic_load_explicit(&s_last_rx_capture_ms, memory_order_acquire);
        const uint32_t now_ms = (uint32_t)((uint64_t)esp_timer_get_time() / 1000u);
        const bool capture_current = last_capture != 0 && now_ms - last_capture <= 100u;
        memcpy(samples, pcm, sizeof(samples));
        RX_RING_ENTER();
        uint32_t accepted = widac_frame_ring_write(&s_rx_ring, samples, WIDAC_PACKET_FRAMES);
        if (!stream_active || !capture_current) {
            /* Keep two capture blocks beyond the ASRC target for USB start margin. */
            widac_frame_ring_keep_latest(&s_rx_ring, WIDAC_RX_PREFILL_FRAMES);
        }
        record_rx_ring_level(widac_frame_ring_used(&s_rx_ring));
        RX_RING_EXIT();
        if (accepted < WIDAC_PACKET_FRAMES) {
            add_counter(&s_stats.rx_ring_dropped, WIDAC_PACKET_FRAMES - accepted);
        }
#endif
        const uint32_t work_us = (uint32_t)esp_timer_get_time() - iteration_started_us;
        atomic_store_explicit(&s_rx_playout_last_work_us, work_us, memory_order_relaxed);
        update_max_counter(&s_rx_playout_max_work_us, work_us);
    }
}
#endif

static widac_status_report_t make_status(void)
{
    widac_status_report_t r = {0};
    r.version = WIDAC_STATUS_VERSION;
    r.role = WIDAC_ROLE_TX ? 1 : 2;
    r.sequence = atomic_fetch_add_explicit(&s_hid_sequence, 1, memory_order_relaxed) + 1u;
    r.tx_usb_frames = atomic_load_explicit(&s_stats.tx_usb_frames, memory_order_relaxed);
    r.tx_ring_dropped = atomic_load_explicit(&s_stats.tx_ring_dropped, memory_order_relaxed);
    r.tx_source_underflow = atomic_load_explicit(&s_stats.tx_source_underflow, memory_order_relaxed);
    r.tx_datagrams = atomic_load_explicit(&s_stats.tx_datagrams, memory_order_relaxed);
    r.tx_send_errors = atomic_load_explicit(&s_stats.tx_send_errors, memory_order_relaxed);
#if WIDAC_ROLE_TX
    /* Version 2 uses the otherwise-unused receiver slots for Source diagnostics. */
    r.rx_datagrams = atomic_load_explicit(&s_wifi_connected, memory_order_relaxed) ? 1u : 0u;
    r.rx_bad_datagrams = atomic_load_explicit(&s_tx_last_send_errno, memory_order_relaxed);
    r.rx_accepted = atomic_load_explicit(&s_tx_send_would_block, memory_order_relaxed);
    r.rx_missing_packets = atomic_load_explicit(&s_tx_send_no_buffer, memory_order_relaxed);
    r.rx_usb_underflow = atomic_load_explicit(&s_tx_send_other_errors, memory_order_relaxed);
    r.rx_ring_dropped = atomic_load_explicit(&s_tx_ap_join_events, memory_order_relaxed);
    r.rx_session_resets = atomic_load_explicit(&s_tx_ap_leave_events, memory_order_relaxed);
#else
    r.rx_datagrams = atomic_load_explicit(&s_stats.rx_datagrams, memory_order_relaxed);
    r.rx_bad_datagrams = atomic_load_explicit(&s_stats.rx_bad_datagrams, memory_order_relaxed);
    r.rx_accepted = atomic_load_explicit(&s_stats.rx_accepted, memory_order_relaxed);
    r.rx_usb_underflow = atomic_load_explicit(&s_stats.rx_usb_underflow, memory_order_relaxed);
    r.rx_ring_dropped = atomic_load_explicit(&s_stats.rx_ring_dropped, memory_order_relaxed);
#endif
#if WIDAC_ROLE_TX
    r.audio_ring_frames = (uint16_t)widac_frame_ring_used(&s_tx_ring);
#else
    r.audio_ring_frames = (uint16_t)widac_frame_ring_used(&s_rx_ring);
#endif
    r.audio_asrc_correction_ppm = (int16_t)atomic_load_explicit(&s_asrc_correction_ppm, memory_order_relaxed);
    portENTER_CRITICAL(&s_jitter_lock);
#if !WIDAC_ROLE_TX
    /* Version 2 uses the otherwise-unused TX slots for Sink jitter diagnostics. */
    r.tx_usb_frames = s_jitter.frame_discontinuities;
    r.tx_ring_dropped = s_jitter.duplicate_packets;
    r.tx_source_underflow = s_jitter.future_packets;
    r.tx_datagrams = s_jitter.stale_packets;
    r.tx_send_errors = s_jitter.sequence_resyncs;
    r.rx_missing_packets = s_jitter.missing_packets;
    r.rx_session_resets = s_jitter.session_resets;
#endif
    portEXIT_CRITICAL(&s_jitter_lock);
    return r;
}

#if WIDAC_RX_RUNTIME_METRICS
static void log_runtime_histogram(const char *name, const widac_runtime_histogram_t *h)
{
    ESP_LOGI(TAG, "runtime-us %s bins<=10,25,50,100,250,500,1000,inf=[%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu] last=%lu",
        name,
        (unsigned long)atomic_load_explicit(&h->bins[0], memory_order_relaxed),
        (unsigned long)atomic_load_explicit(&h->bins[1], memory_order_relaxed),
        (unsigned long)atomic_load_explicit(&h->bins[2], memory_order_relaxed),
        (unsigned long)atomic_load_explicit(&h->bins[3], memory_order_relaxed),
        (unsigned long)atomic_load_explicit(&h->bins[4], memory_order_relaxed),
        (unsigned long)atomic_load_explicit(&h->bins[5], memory_order_relaxed),
        (unsigned long)atomic_load_explicit(&h->bins[6], memory_order_relaxed),
        (unsigned long)atomic_load_explicit(&h->bins[7], memory_order_relaxed),
        (unsigned long)atomic_load_explicit(&h->last_us, memory_order_relaxed));
}
static unsigned long runtime_stack_free(TaskHandle_t task)
{
    return task ? (unsigned long)uxTaskGetStackHighWaterMark(task) : 0;
}
static void log_rx_runtime(void)
{
    log_runtime_histogram("callback", &s_rx_callback_time);
    log_runtime_histogram("ring-wait", &s_rx_lock_wait_time);
    log_runtime_histogram("ring-hold", &s_rx_lock_hold_time);
    const TaskHandle_t capture = (TaskHandle_t)atomic_load_explicit(&s_rx_capture_task, memory_order_relaxed);
    ESP_LOGI(TAG, "runtime-memory internal-free=%lu internal-min=%lu stack-free-min-bytes rx=%lu play=%lu mic=%lu mic-known=%u status=%lu",
        (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        runtime_stack_free(s_rx_receiver_task), runtime_stack_free(s_rx_playout_task),
        runtime_stack_free(capture), capture != NULL ? 1u : 0u,
        (unsigned long)uxTaskGetStackHighWaterMark(NULL));
}
#endif

static void status_task(void *context)
{
    (void)context;
    uint64_t previous_cycle_us = (uint64_t)esp_timer_get_time();
    for (;;) {
        const uint64_t now_us = (uint64_t)esp_timer_get_time();
        const uint32_t interval_us = (uint32_t)(now_us - previous_cycle_us);
        previous_cycle_us = now_us;
        atomic_store_explicit(&s_hid_diagnostics.last_loop_interval_us, interval_us,
                              memory_order_relaxed);
        update_max_counter(&s_hid_diagnostics.max_loop_interval_us, interval_us);
        add_counter(&s_hid_diagnostics.status_task_cycles, 1);
#if WIDAC_RX_RUNTIME_METRICS
        /* Task context only; instrumentation/logging cost must be measured. */
        if (atomic_load_explicit(&s_hid_diagnostics.status_task_cycles, memory_order_relaxed) % 100u == 0)
            log_rx_runtime();
#endif
#if defined(WIDAC_RX_CLOCK_V2) && defined(WIDAC_RX_CLOCK_LOG)
        /* Optional diagnostic profile only, at most one line per ~10 s.
         * Never use logging in a timing-acceptance run without measuring its cost. */
        if (atomic_load_explicit(&s_hid_diagnostics.status_task_cycles, memory_order_relaxed) % 100u == 0) {
            ESP_LOGI(TAG, "clock-v2 budgets hold=%lu extra=%lu stale-frames=%lu",
                (unsigned long)atomic_load_explicit(&s_rx_clock_hold_budgets, memory_order_relaxed),
                (unsigned long)atomic_load_explicit(&s_rx_clock_extra_budgets, memory_order_relaxed),
                (unsigned long)atomic_load_explicit(&s_rx_clock_stale_frames, memory_order_relaxed));
#if WIDAC_RX_PACKET_RECOVERY
            ESP_LOGI(TAG, "packet-recovery generated missing=%lu concealed=%lu hard-zero=%lu modified-valid=%lu",
                (unsigned long)atomic_load_explicit(&s_packet_recovery_missing, memory_order_relaxed),
                (unsigned long)atomic_load_explicit(&s_packet_recovery_concealed, memory_order_relaxed),
                (unsigned long)atomic_load_explicit(&s_packet_recovery_hard_zero, memory_order_relaxed),
                (unsigned long)atomic_load_explicit(&s_packet_recovery_modified, memory_order_relaxed));
#endif
#if WIDAC_RX_LIFECYCLE
            widac_mic_service_t mic;
            if (uac_device_mic_service_snapshot(&mic)) {
                ESP_LOGI(TAG, "uac-service produced=%lu queued=%lu pending=%lu epoch-discard=%lu overwrite=%lu rejected=%lu partial=%lu errors=%lu cross-epoch=%lu",
                    (unsigned long)mic.produced_bytes, (unsigned long)mic.queued_bytes,
                    (unsigned long)mic.pending_bytes, (unsigned long)mic.discarded_epoch_bytes,
                    (unsigned long)mic.discarded_overwrite_bytes, (unsigned long)mic.rejected_callback_bytes,
                    (unsigned long)mic.partial_writes, (unsigned long)mic.callback_errors,
                    (unsigned long)mic.cross_epoch_queued_bytes);
            }
#endif
        }
#endif

        const bool mounted = tud_mounted();
        const bool ready = mounted && tud_hid_ready();
        if (!mounted) {
            add_counter(&s_hid_diagnostics.not_mounted_skips, 1);
        } else if (!ready) {
            add_counter(&s_hid_diagnostics.not_ready_skips, 1);
        } else {
            add_counter(&s_hid_diagnostics.report_attempts, 1);
            atomic_store_explicit(&s_hid_diagnostics.last_report_attempt_ms,
                (uint32_t)(now_us / 1000u), memory_order_relaxed);
            widac_status_report_t report = make_status();
            if (tud_hid_report(2, &report, sizeof(report))) {
                add_counter(&s_hid_diagnostics.report_accepted, 1);
            } else {
                add_counter(&s_hid_diagnostics.report_rejected, 1);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static widac_hid_diagnostics_report_t make_hid_diagnostics_report(void)
{
    widac_hid_diagnostics_report_t report = {0};
    const bool mounted = tud_mounted();
    const bool ready = mounted && tud_hid_ready();
    report.version = WIDAC_HID_DIAGNOSTICS_VERSION;
    report.role = WIDAC_ROLE_TX ? 1u : 2u;
    report.flags = (uint16_t)((mounted ? 1u : 0u) | (ready ? 2u : 0u));
    report.status_task_cycles = atomic_load_explicit(&s_hid_diagnostics.status_task_cycles,
                                                       memory_order_relaxed);
    report.not_mounted_skips = atomic_load_explicit(&s_hid_diagnostics.not_mounted_skips,
                                                      memory_order_relaxed);
    report.not_ready_skips = atomic_load_explicit(&s_hid_diagnostics.not_ready_skips,
                                                   memory_order_relaxed);
    report.report_attempts = atomic_load_explicit(&s_hid_diagnostics.report_attempts,
                                                   memory_order_relaxed);
    report.report_accepted = atomic_load_explicit(&s_hid_diagnostics.report_accepted,
                                                   memory_order_relaxed);
    report.report_rejected = atomic_load_explicit(&s_hid_diagnostics.report_rejected,
                                                   memory_order_relaxed);
    report.report_completed = atomic_load_explicit(&s_hid_diagnostics.report_completed,
                                                    memory_order_relaxed);
    report.report_failed = atomic_load_explicit(&s_hid_diagnostics.report_failed,
                                                memory_order_relaxed);
    report.last_loop_interval_us = atomic_load_explicit(&s_hid_diagnostics.last_loop_interval_us,
                                                          memory_order_relaxed);
    report.max_loop_interval_us = atomic_load_explicit(&s_hid_diagnostics.max_loop_interval_us,
                                                         memory_order_relaxed);
    report.last_report_attempt_ms = atomic_load_explicit(&s_hid_diagnostics.last_report_attempt_ms,
                                                           memory_order_relaxed);
    report.last_report_complete_ms = atomic_load_explicit(&s_hid_diagnostics.last_report_complete_ms,
                                                            memory_order_relaxed);
    report.uptime_ms = (uint32_t)((uint64_t)esp_timer_get_time() / 1000u);
    return report;
}

static widac_wifi_diagnostics_report_t make_wifi_diagnostics_report(void)
{
    widac_wifi_diagnostics_report_t report;
    portENTER_CRITICAL(&s_wifi_diagnostics_lock);
    report = s_wifi_diagnostics;
    portEXIT_CRITICAL(&s_wifi_diagnostics_lock);
    return report;
}

static widac_audio_diagnostics_report_t make_audio_diagnostics_report(void)
{
    widac_audio_diagnostics_report_t report = {0};
    report.version = 1;
    report.role = WIDAC_ROLE_TX ? 1 : 2;
#if !WIDAC_ROLE_TX
    report.uptime_ms = (uint32_t)((uint64_t)esp_timer_get_time() / 1000u);
    report.last_underflow_uptime_ms = atomic_load_explicit(&s_rx_last_underflow_uptime_ms,
                                                            memory_order_relaxed);
    report.last_underflow_available_frames = clamp_u16(atomic_load_explicit(
        &s_rx_last_underflow_available_frames, memory_order_relaxed));
    report.last_underflow_callback_frames = clamp_u16(atomic_load_explicit(
        &s_rx_last_underflow_callback_frames, memory_order_relaxed));
    report.last_underflow_missing_frames = clamp_u16(atomic_load_explicit(
        &s_rx_last_underflow_missing_frames, memory_order_relaxed));
    report.last_underflow_reason = clamp_u16(atomic_load_explicit(
        &s_rx_last_underflow_reason, memory_order_relaxed));
    RX_RING_ENTER();
    report.ring_current_frames = clamp_u16(widac_frame_ring_used(&s_rx_ring));
    if (atomic_load_explicit(&s_rx_stream_active, memory_order_relaxed)) report.flags |= 1u;
    if (s_rx_asrc.primed) report.flags |= 2u;
    RX_RING_EXIT();
    uint32_t ring_min = atomic_load_explicit(&s_rx_ring_min_frames, memory_order_relaxed);
    report.ring_min_frames = clamp_u16(ring_min == UINT32_MAX ? 0 : ring_min);
    report.ring_max_frames = clamp_u16(atomic_load_explicit(&s_rx_ring_max_frames,
                                                            memory_order_relaxed));
    portENTER_CRITICAL(&s_jitter_lock);
    report.jitter_current_packets = clamp_u16(s_jitter.queued);
    portEXIT_CRITICAL(&s_jitter_lock);
    uint32_t jitter_min = atomic_load_explicit(&s_rx_jitter_min_packets, memory_order_relaxed);
    report.jitter_min_packets = clamp_u16(jitter_min == UINT32_MAX ? 0 : jitter_min);
    report.jitter_max_packets = clamp_u16(atomic_load_explicit(&s_rx_jitter_max_packets,
                                                               memory_order_relaxed));
    report.callback_last_us = clamp_u16(atomic_load_explicit(&s_rx_callback_last_us,
                                                              memory_order_relaxed));
    report.callback_max_us = clamp_u16(atomic_load_explicit(&s_rx_callback_max_us,
                                                            memory_order_relaxed));
    report.playout_last_interval_us = clamp_u16(atomic_load_explicit(
        &s_rx_playout_last_interval_us, memory_order_relaxed));
    report.playout_max_interval_us = clamp_u16(atomic_load_explicit(
        &s_rx_playout_max_interval_us, memory_order_relaxed));
    report.playout_last_work_us = clamp_u16(atomic_load_explicit(&s_rx_playout_last_work_us,
                                                                 memory_order_relaxed));
    report.playout_max_work_us = clamp_u16(atomic_load_explicit(&s_rx_playout_max_work_us,
                                                               memory_order_relaxed));
    report.packet_last_interarrival_us = clamp_u16(atomic_load_explicit(
        &s_rx_packet_last_interarrival_us, memory_order_relaxed));
    report.packet_max_interarrival_us = clamp_u16(atomic_load_explicit(
        &s_rx_packet_max_interarrival_us, memory_order_relaxed));
    report.underflow_event_count = atomic_load_explicit(&s_rx_underflow_event_count,
                                                        memory_order_relaxed);
    report.underflow_frames = atomic_load_explicit(&s_stats.rx_usb_underflow,
                                                   memory_order_relaxed);
#endif
    return report;
}

static widac_audio_startup_diagnostics_report_t make_audio_startup_diagnostics_report(void)
{
    widac_audio_startup_diagnostics_report_t report = {0};
    report.version = 4;
    report.role = WIDAC_ROLE_TX ? 1 : 2;
    report.uptime_ms = (uint32_t)((uint64_t)esp_timer_get_time() / 1000u);
#if !WIDAC_ROLE_TX
    report.prefill_wait_frames = atomic_load_explicit(&s_rx_prefill_wait_frames,
                                                       memory_order_relaxed);
    report.prefill_wait_events = atomic_load_explicit(&s_rx_prefill_wait_events,
                                                       memory_order_relaxed);
    report.hard_underflow_frames = atomic_load_explicit(&s_rx_hard_underflow_frames,
                                                         memory_order_relaxed);
    report.hard_underflow_events = atomic_load_explicit(&s_rx_hard_underflow_events,
                                                         memory_order_relaxed);
    report.session_reset_silence_frames = atomic_load_explicit(
        &s_rx_session_reset_silence_frames, memory_order_relaxed);
    report.session_reset_silence_events = atomic_load_explicit(
        &s_rx_session_reset_silence_events, memory_order_relaxed);
    report.last_prefill_uptime_ms = atomic_load_explicit(&s_rx_prefill_last_uptime_ms,
                                                          memory_order_relaxed);
    report.last_hard_underflow_uptime_ms = atomic_load_explicit(
        &s_rx_hard_underflow_last_uptime_ms, memory_order_relaxed);
    report.last_session_reset_silence_uptime_ms = atomic_load_explicit(
        &s_rx_session_reset_silence_last_uptime_ms, memory_order_relaxed);
    report.target_frames = (uint16_t)WIDAC_RX_ASRC_TARGET_FRAMES;
    report.callback_frames = (uint16_t)(48u * CONFIG_UAC_MIC_INTERVAL_MS);
    RX_RING_ENTER();
    report.stream_prefill_trimmed_frames = atomic_load_explicit(
        &s_rx_stream_prefill_trimmed_frames, memory_order_relaxed);
    report.stream_start_available_frames = clamp_u16(atomic_load_explicit(
        &s_rx_stream_start_available_frames, memory_order_relaxed));
    report.stream_start_correction_ppm = (int16_t)atomic_load_explicit(
        &s_rx_stream_start_correction_ppm, memory_order_relaxed);
    /* v4 carries the last stream-start generation whose trim/read telemetry was
     * committed. This keeps the token and sticky start fields in one snapshot. */
    const uint32_t stream_generation = atomic_load_explicit(&s_rx_asrc_stream_generation,
                                                             memory_order_relaxed);
    report.flags |= (uint16_t)((stream_generation & UINT32_C(0x3FFF)) << 2);
    if (atomic_load_explicit(&s_rx_stream_active, memory_order_relaxed)) report.flags |= 1u;
    if (s_rx_asrc.primed) report.flags |= 2u;
    RX_RING_EXIT();
#endif
    return report;
}

static widac_usb_transport_diagnostics_report_t make_usb_transport_diagnostics_report(void)
{
    widac_usb_transport_diagnostics_report_t report = {0};
    uint32_t dcd_complete_count = 0;
    uint32_t event_received_count = 0;
    uint32_t event_queued_count = 0;
    uint32_t event_queue_failed_count = 0;
    uint32_t event_dispatched_count = 0;
    uint32_t last_event_length = 0;
    uint32_t last_event_result = 0;
    const bool mounted = tud_mounted();
    const bool ready = mounted && tud_hid_ready();
    report.version = 1;
    report.role = WIDAC_ROLE_TX ? 1u : 2u;
    report.flags = (uint16_t)((mounted ? 1u : 0u) | (ready ? 2u : 0u));
    report.uptime_ms = (uint32_t)((uint64_t)esp_timer_get_time() / 1000u);
    widac_tinyusb_hid_in_diag_snapshot(&dcd_complete_count,
                                       &event_received_count,
                                       &event_queued_count,
                                       &event_queue_failed_count,
                                       &event_dispatched_count,
                                       &last_event_length,
                                       &last_event_result);
    report.dcd_complete_count = dcd_complete_count;
    report.event_received_count = event_received_count;
    report.event_queued_count = event_queued_count;
    report.event_queue_failed_count = event_queue_failed_count;
    report.event_dispatched_count = event_dispatched_count;
    report.last_event_length = last_event_length;
    report.last_event_result = last_event_result;
    report.app_report_completed_count = atomic_load_explicit(
        &s_hid_diagnostics.report_completed, memory_order_relaxed);
    return report;
}

static void make_underflow_trace_report(
    uint8_t payload[WIDAC_UNDERFLOW_TRACE_PAYLOAD_BYTES])
{
    widac_underflow_trace_event_t events[WIDAC_UNDERFLOW_TRACE_CAPACITY] = {0};
    uint8_t event_count = 0;
    uint16_t total_events_low16 = 0;
    uint16_t overwritten_events_low16 = 0;
#if !WIDAC_ROLE_TX
    portENTER_CRITICAL(&s_rx_underflow_trace_lock);
    const uint8_t count = s_rx_underflow_trace_count;
    const uint8_t first = (uint8_t)((s_rx_underflow_trace_next +
        WIDAC_UNDERFLOW_TRACE_CAPACITY - count) % WIDAC_UNDERFLOW_TRACE_CAPACITY);
    event_count = count;
    total_events_low16 = (uint16_t)s_rx_underflow_trace_total_events;
    overwritten_events_low16 = (uint16_t)s_rx_underflow_trace_overwritten_events;
    for (uint8_t i = 0; i < count; ++i) {
        const uint8_t index = (uint8_t)((first + i) % WIDAC_UNDERFLOW_TRACE_CAPACITY);
        events[i] = s_rx_underflow_trace[index];
    }
    portEXIT_CRITICAL(&s_rx_underflow_trace_lock);
#endif
    widac_underflow_trace_encode(payload, WIDAC_ROLE_TX ? 1u : 2u,
                                 total_events_low16, overwritten_events_low16,
                                 events, event_count);
}

void tud_hid_report_complete_cb(uint8_t instance, const uint8_t *report, uint16_t length)
{
    (void)instance;
    if (report != NULL && length > 0 && report[0] == 2u) {
        add_counter(&s_hid_diagnostics.report_completed, 1);
        atomic_store_explicit(&s_hid_diagnostics.last_report_complete_ms,
            (uint32_t)((uint64_t)esp_timer_get_time() / 1000u), memory_order_relaxed);
    }
}

void tud_hid_report_failed_cb(uint8_t instance, hid_report_type_t report_type,
                              const uint8_t *report, uint16_t transferred_bytes)
{
    (void)instance;
    (void)transferred_bytes;
    if (report_type == HID_REPORT_TYPE_INPUT && report != NULL &&
        report[0] == 2u) {
        add_counter(&s_hid_diagnostics.report_failed, 1);
    }
}

uint16_t tud_hid_get_report_cb(uint8_t instance,uint8_t report_id,hid_report_type_t report_type,
                               uint8_t *buffer,uint16_t requested)
{
    (void)instance;
    if(report_id==3&&report_type==HID_REPORT_TYPE_FEATURE&&requested>0) {
        widac_hid_diagnostics_report_t report=make_hid_diagnostics_report();
        uint16_t n=requested<sizeof(report)?requested:(uint16_t)sizeof(report);
        memcpy(buffer,&report,n);
        return n;
    }
    if(report_id==4&&report_type==HID_REPORT_TYPE_FEATURE&&requested>0) {
        widac_wifi_diagnostics_report_t report=make_wifi_diagnostics_report();
        uint16_t n=requested<sizeof(report)?requested:(uint16_t)sizeof(report);
        memcpy(buffer,&report,n);
        return n;
    }
    if(report_id==5&&report_type==HID_REPORT_TYPE_FEATURE&&requested>0) {
        widac_audio_diagnostics_report_t report=make_audio_diagnostics_report();
        uint16_t n=requested<sizeof(report)?requested:(uint16_t)sizeof(report);
        memcpy(buffer,&report,n);
        return n;
    }
    if(report_id==6&&report_type==HID_REPORT_TYPE_FEATURE&&requested>0) {
        widac_audio_startup_diagnostics_report_t report=make_audio_startup_diagnostics_report();
        uint16_t n=requested<sizeof(report)?requested:(uint16_t)sizeof(report);
        memcpy(buffer,&report,n);
        return n;
    }
    if(report_id==7&&report_type==HID_REPORT_TYPE_FEATURE&&requested>0) {
        widac_usb_transport_diagnostics_report_t report=make_usb_transport_diagnostics_report();
        uint16_t n=requested<sizeof(report)?requested:(uint16_t)sizeof(report);
        memcpy(buffer,&report,n);
        return n;
    }
    if(report_id==8&&report_type==HID_REPORT_TYPE_FEATURE&&requested>0) {
        uint8_t report[WIDAC_UNDERFLOW_TRACE_PAYLOAD_BYTES];
        make_underflow_trace_report(report);
        uint16_t n=requested<sizeof(report)?requested:(uint16_t)sizeof(report);
        memcpy(buffer,report,n);
        return n;
    }
    if(report_id!=2||report_type!=HID_REPORT_TYPE_INPUT||requested==0) return 0;
    widac_status_report_t report=make_status();
    uint16_t n=requested<sizeof(report)?requested:(uint16_t)sizeof(report);
    memcpy(buffer,&report,n);
    return n;
}

void tud_hid_set_report_cb(uint8_t instance,uint8_t report_id,hid_report_type_t report_type,
                           const uint8_t *buffer,uint16_t length)
{
    (void)instance; (void)report_id; (void)report_type; (void)buffer; (void)length;
}

#if CONFIG_USB_DEVICE_UAC_AS_PART
/* The composite application owns TinyUSB's global callbacks in AS_PART mode. */
void tud_mount_cb(void)
{
    uac_device_notify_bus_event(UAC_DEVICE_BUS_MOUNTED);
}

void tud_umount_cb(void)
{
    uac_device_notify_bus_event(UAC_DEVICE_BUS_UNMOUNTED);
}

void tud_suspend_cb(bool remote_wakeup_en)
{
    (void)remote_wakeup_en;
    uac_device_notify_bus_event(UAC_DEVICE_BUS_SUSPENDED);
}

void tud_resume_cb(void)
{
    uac_device_notify_bus_event(UAC_DEVICE_BUS_RESUMED);
}
#endif

void app_main(void)
{
#if WIDAC_ROLE_TX || !WIDAC_RX_COMPACT_RAM
    widac_frame_ring_init(&s_tx_ring);
#endif
    widac_frame_ring_init(&s_rx_ring);
    widac_jitter_init(&s_jitter);
#if WIDAC_RX_PACKET_RECOVERY
    widac_packet_recovery_init_mode(&s_packet_recovery,
        (widac_audio_recovery_mode_t)WIDAC_RX_PACKET_RECOVERY_MODE);
#endif
#if !WIDAC_ROLE_TX
#if WIDAC_RX_ADAPTIVE_ASRC
    s_rx_ring_mutex = xSemaphoreCreateMutexStatic(&s_rx_ring_mutex_storage);
    ESP_ERROR_CHECK(s_rx_ring_mutex != NULL ? ESP_OK : ESP_ERR_NO_MEM);
#endif
    rx_asrc_reset();
#if WIDAC_RX_RATE_ESTIMATOR
#if WIDAC_RX_OBSERVER_PROFILE
    widac_rate_observer_init_profile(&s_rate_observer,
        (widac_rate_observer_profile_t)WIDAC_RX_OBSERVER_PROFILE);
#else
    widac_rate_observer_init(&s_rate_observer);
#endif
#endif
#if WIDAC_RX_ADAPTIVE_JITTER
    widac_adaptive_playout_config_t playout_config =
        widac_adaptive_playout_defaults(true, WIDAC_RX_JITTER_RESERVE_MS);
    playout_config.reserve_guard = WIDAC_RX_JITTER_RESERVE_GUARD != 0;
    ESP_ERROR_CHECK(widac_adaptive_playout_init(&s_adaptive_playout,
        &playout_config) ? ESP_OK : ESP_ERR_INVALID_ARG);
#endif
#endif
#if WIDAC_DUPLEX_EXPERIMENT
#if WIDAC_ROLE_TX
    ESP_ERROR_CHECK(widac_reverse_audio_init(true, &s_rx_ring, &s_jitter, &s_wifi_connected));
#else
    ESP_ERROR_CHECK(widac_reverse_audio_init(false, &s_tx_ring, NULL, &s_wifi_connected));
#endif
#endif
    start_wifi();

    uac_device_config_t config = {
        .output_cb = playback_cb,
        .input_cb = capture_cb,
#if WIDAC_DUPLEX_EXPERIMENT && WIDAC_ROLE_TX
        .input_epoch_cb = reverse_input_epoch,
#elif WIDAC_RX_LIFECYCLE && !WIDAC_ROLE_TX
        .input_epoch_cb = rx_input_epoch,
#endif
        .set_mute_cb = set_mute,
        .set_volume_cb = set_volume,
        .stream_state_cb = set_stream_state,
        .cb_ctx = NULL,
        .spk_itf_num = 1,
        .mic_itf_num = 2,
    };
    ESP_ERROR_CHECK(uac_device_init(&config));

#if WIDAC_ROLE_TX
    /* Keep UDP work below UAC/TinyUSB (priority 5) so catch-up sends cannot starve USB. */
    BaseType_t ok = xTaskCreatePinnedToCore(sender_task,"widac_tx",6144,NULL,
                                             WIDAC_TX_TASK_PRIORITY,NULL,1);
    ESP_ERROR_CHECK(ok == pdPASS ? ESP_OK : ESP_FAIL);
#else
    /* R23 isolates receiver service after R22 improved playout cadence but had
     * one burst with missing sequence slots and ring underflow. Keep the higher
     * playout priority and restore RX to 7; leave buffers and packet profile fixed. */
    BaseType_t rx_ok = xTaskCreatePinnedToCore(receiver_task,"widac_rx",6144,NULL,7,WIDAC_RX_RECEIVER_HANDLE,1);
    BaseType_t play_ok = xTaskCreatePinnedToCore(playout_task,"widac_play",6144,NULL,7,WIDAC_RX_PLAYOUT_HANDLE,1);
    ESP_ERROR_CHECK(rx_ok == pdPASS && play_ok == pdPASS ? ESP_OK : ESP_FAIL);
#endif
#if WIDAC_DUPLEX_EXPERIMENT
    ESP_ERROR_CHECK(widac_reverse_audio_start());
    ESP_LOGW(TAG, "Experimental reverse audio v1 enabled on UDP49001; full-duplex physical qualification pending");
#endif
    BaseType_t wifi_diag_ok = xTaskCreatePinnedToCore(wifi_diagnostics_task,"widac_wifi_diag",4096,NULL,2,NULL,1);
    ESP_ERROR_CHECK(wifi_diag_ok == pdPASS ? ESP_OK : ESP_FAIL);
    BaseType_t hid_ok = xTaskCreatePinnedToCore(status_task,"widac_status",3072,NULL,4,NULL,1);
    ESP_ERROR_CHECK(hid_ok == pdPASS ? ESP_OK : ESP_FAIL);

#if WIDAC_ROLE_TX
    ESP_LOGI(TAG,"WiDAC TX: UAC2 playback to 48 kHz stereo PCM16 over local UDP; 240-frame packets");
#else
    ESP_LOGI(TAG,"RX profile=%s asrc=%d estimator=%d kernel=%d jitter=%d lifecycle=%d usb-demand=%d",
             WIDAC_RX_PROFILE_NAME, WIDAC_RX_ADAPTIVE_ASRC,
             WIDAC_RX_RATE_ESTIMATOR, WIDAC_RX_KERNEL, WIDAC_RX_ADAPTIVE_JITTER,
             WIDAC_RX_LIFECYCLE, WIDAC_RX_USB_DEMAND);
    ESP_LOGI(TAG,"WiDAC RX: local UDP jitter buffer/ASRC to UAC2 capture; target ring %u frames",
             (unsigned)WIDAC_RX_ASRC_TARGET_FRAMES);
#ifdef WIDAC_RX_CLOCK_V2
    ESP_LOGI(TAG,"Experimental clock-v2: Q32 PI, guarded ring, bounded packet service");
#endif
#endif
}

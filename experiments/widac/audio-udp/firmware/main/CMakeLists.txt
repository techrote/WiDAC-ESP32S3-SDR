include("${CMAKE_CURRENT_LIST_DIR}/widac_profiles.cmake")
set(WIDAC_REVERSE_SOURCES)
if(WIDAC_DUPLEX_EXPERIMENT)
    list(APPEND WIDAC_REVERSE_SOURCES "widac_reverse_core.c" "widac_reverse_audio.c")
endif()
idf_component_register(
    SRCS "main.c" "usb_descriptors.c" ${WIDAC_REVERSE_SOURCES}
         "${CMAKE_CURRENT_LIST_DIR}/../../protocol/widac_wire.c"
         "${CMAKE_CURRENT_LIST_DIR}/../../protocol/widac_jitter.c"
         "${CMAKE_CURRENT_LIST_DIR}/../../protocol/widac_frame_ring.c"
         "${CMAKE_CURRENT_LIST_DIR}/../../protocol/widac_underflow_trace.c"
         "${CMAKE_CURRENT_LIST_DIR}/../../protocol/widac_adaptive_clock.c"
         "${CMAKE_CURRENT_LIST_DIR}/../../protocol/widac_resampler.c"
         "${CMAKE_CURRENT_LIST_DIR}/../../protocol/widac_audio_recovery.c"
         "${CMAKE_CURRENT_LIST_DIR}/../../protocol/widac_adaptive_playout.c"
    INCLUDE_DIRS "." "${CMAKE_CURRENT_LIST_DIR}/../../protocol"
    REQUIRES usb_device_uac espressif__tinyusb esp_event esp_netif esp_wifi nvs_flash esp_timer
)
idf_component_set_property(main WHOLE_ARCHIVE ON)

if(WIDAC_PROFILE_CLOCK_V2)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE WIDAC_RX_CLOCK_V2=1)
endif()
if(WIDAC_RX_CLOCK_LOG)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE WIDAC_RX_CLOCK_LOG=1)
endif()
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    WIDAC_RX_PROFILE_NAME="${WIDAC_EFFECTIVE_PROFILE}"
    WIDAC_RX_ADAPTIVE_ASRC=${WIDAC_PROFILE_ASRC}
    WIDAC_RX_V2_CONTROL=${WIDAC_PROFILE_V2_CONTROL}
    WIDAC_RX_RATE_ESTIMATOR=${WIDAC_PROFILE_ESTIMATOR}
    WIDAC_RX_OBSERVER_PROFILE=${WIDAC_PROFILE_OBSERVER_KIND}
    WIDAC_RX_OBSERVER_PHASE=${WIDAC_PROFILE_OBSERVER_PHASE}
    WIDAC_RX_PHASE_SERVO=${WIDAC_PROFILE_PHASE_SERVO}
    WIDAC_RX_KERNEL=${WIDAC_PROFILE_KERNEL}
    WIDAC_RX_RECOVERY=${WIDAC_PROFILE_RECOVERY}
    WIDAC_RX_ADAPTIVE_JITTER=${WIDAC_PROFILE_JITTER}
    WIDAC_RX_JITTER_RESERVE_GUARD=${WIDAC_PROFILE_JITTER_GUARD}
    WIDAC_RX_LIFECYCLE=${WIDAC_PROFILE_LIFECYCLE}
    WIDAC_RX_USB_DEMAND=${WIDAC_PROFILE_USB_DEMAND}
    WIDAC_RX_USB_CENTERED=${WIDAC_PROFILE_USB_CENTERED}
    WIDAC_RX_USB_HYBRID=${WIDAC_PROFILE_USB_HYBRID}
    WIDAC_RX_PACKET_RECOVERY=${WIDAC_PROFILE_PACKET_RECOVERY}
    WIDAC_RX_PACKET_RECOVERY_MODE=${WIDAC_PROFILE_PACKET_RECOVERY_MODE}
    WIDAC_RX_COMPACT_RAM=${WIDAC_PROFILE_COMPACT_RAM}
    WIDAC_RX_RUNTIME_METRICS=${WIDAC_PROFILE_RUNTIME_METRICS}
    WIDAC_SPK_HANDOFF=${WIDAC_PROFILE_SPK_HANDOFF}
    WIDAC_DUPLEX_EXPERIMENT=${WIDAC_PROFILE_DUPLEX}
    WIDAC_RX_TARGET_FRAMES=${WIDAC_PROFILE_TARGET}
    WIDAC_RX_JITTER_RESERVE_MS=${WIDAC_PROFILE_RESERVE_MS}
)

if(NOT DEFINED WIDAC_WIFI_COUNTRY_CODE)
    set(WIDAC_WIFI_COUNTRY_CODE "01")
endif()
set(WIDAC_SUPPORTED_WIFI_COUNTRIES 01 AT AU BE BG BR CA CH CN CY CZ DE DK EE ES FI FR GB GR HK HR HU IE IN IS IT JP KR LI LT LU LV MT MX NL NO NZ PL PT RO SE SI SK TW US)
if(NOT WIDAC_WIFI_COUNTRY_CODE IN_LIST WIDAC_SUPPORTED_WIFI_COUNTRIES)
    message(FATAL_ERROR "WIDAC_WIFI_COUNTRY_CODE must be 01 or a country code supported by ESP-IDF 5.5.6")
endif()
if(NOT DEFINED WIDAC_NETWORK_TAG)
    set(WIDAC_NETWORK_TAG "LINK-24")
endif()
if(NOT WIDAC_NETWORK_TAG MATCHES "^[A-Z0-9-]+$")
    message(FATAL_ERROR "WIDAC_NETWORK_TAG must contain only uppercase letters, digits, and hyphens")
endif()
string(LENGTH "WIDAC-${WIDAC_NETWORK_TAG}" WIDAC_SSID_LENGTH)
if(WIDAC_SSID_LENGTH GREATER 32)
    message(FATAL_ERROR "WIDAC network tag makes an SSID longer than the 32-byte Wi-Fi limit")
endif()

if(WIDAC_ROLE STREQUAL "tx")
    if(NOT DEFINED WIDAC_AP_CHANNEL)
        set(WIDAC_AP_CHANNEL 6)
    endif()
    if(NOT WIDAC_AP_CHANNEL MATCHES "^(1|6|11|13)$")
        message(FATAL_ERROR "WIDAC_AP_CHANNEL must be 1, 6, 11, or 13")
    endif()
    if(WIDAC_AP_CHANNEL STREQUAL "13" AND WIDAC_WIFI_COUNTRY_CODE STREQUAL "01")
        message(FATAL_ERROR "Channel 13 requires an explicit local Wi-Fi country code; pass -WifiCountryCode GB for the UK profile")
    endif()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE WIDAC_ROLE_TX=1)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE WIDAC_AP_CHANNEL=${WIDAC_AP_CHANNEL})
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE WIDAC_ROLE_TX=0)
endif()
target_compile_definitions(${COMPONENT_LIB} PRIVATE WIDAC_WIFI_COUNTRY_CODE=\"${WIDAC_WIFI_COUNTRY_CODE}\")
target_compile_definitions(${COMPONENT_LIB} PRIVATE WIDAC_NETWORK_TAG=\"${WIDAC_NETWORK_TAG}\")

set(UAC_COMPONENT_ROOT "${CMAKE_CURRENT_LIST_DIR}/../components/usb_device_uac")
target_include_directories(${COMPONENT_LIB} PRIVATE
    "${UAC_COMPONENT_ROOT}/tusb"
    "${UAC_COMPONENT_ROOT}/tusb_uac"
)
idf_component_get_property(TINYUSB_COMPONENT_LIB espressif__tinyusb COMPONENT_LIB)
target_include_directories(${TINYUSB_COMPONENT_LIB} BEFORE PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}"
    "${UAC_COMPONENT_ROOT}/tusb"
    "${UAC_COMPONENT_ROOT}/tusb_uac"
)
idf_component_get_property(UAC_COMPONENT_LIB usb_device_uac COMPONENT_LIB)
target_include_directories(${UAC_COMPONENT_LIB} BEFORE PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}"
    "${UAC_COMPONENT_ROOT}/tusb"
    "${UAC_COMPONENT_ROOT}/tusb_uac"
)

# Component-local switches preserve the historical path when both are zero.
target_compile_definitions(${UAC_COMPONENT_LIB} PRIVATE
    WIDAC_UAC_MIC_EPOCH=${WIDAC_PROFILE_LIFECYCLE}
    WIDAC_UAC_MIC_DEMAND=${WIDAC_PROFILE_USB_DEMAND}
    WIDAC_UAC_MIC_CENTERED=${WIDAC_PROFILE_USB_CENTERED}
    WIDAC_UAC_MIC_HYBRID=${WIDAC_PROFILE_USB_HYBRID}
    WIDAC_UAC_SPK_HANDOFF=${WIDAC_PROFILE_SPK_HANDOFF}
)

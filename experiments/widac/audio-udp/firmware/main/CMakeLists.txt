idf_component_register(
    SRCS "main.c" "usb_descriptors.c"
         "${CMAKE_CURRENT_LIST_DIR}/../../protocol/widac_wire.c"
         "${CMAKE_CURRENT_LIST_DIR}/../../protocol/widac_jitter.c"
         "${CMAKE_CURRENT_LIST_DIR}/../../protocol/widac_frame_ring.c"
         "${CMAKE_CURRENT_LIST_DIR}/../../protocol/widac_underflow_trace.c"
    INCLUDE_DIRS "." "${CMAKE_CURRENT_LIST_DIR}/../../protocol"
    REQUIRES usb_device_uac espressif__tinyusb esp_event esp_netif esp_wifi nvs_flash esp_timer
)
idf_component_set_property(main WHOLE_ARCHIVE ON)

option(WIDAC_RX_CLOCK_V2 "Experimental RX Q32 PI and adaptive packet service" OFF)
option(WIDAC_RX_CLOCK_LOG "Optional low-frequency experimental clock diagnostics" OFF)
if(WIDAC_RX_CLOCK_V2)
    if(WIDAC_ROLE STREQUAL "tx")
        message(FATAL_ERROR "WIDAC_RX_CLOCK_V2 is RX-only")
    endif()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE WIDAC_RX_CLOCK_V2=1)
endif()
if(WIDAC_RX_CLOCK_LOG)
    if(NOT WIDAC_RX_CLOCK_V2)
        message(FATAL_ERROR "WIDAC_RX_CLOCK_LOG requires WIDAC_RX_CLOCK_V2")
    endif()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE WIDAC_RX_CLOCK_LOG=1)
endif()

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

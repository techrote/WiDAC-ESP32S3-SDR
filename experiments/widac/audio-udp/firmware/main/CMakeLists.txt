idf_component_register(
    SRCS "main.c" "usb_descriptors.c"
         "${CMAKE_CURRENT_LIST_DIR}/../../protocol/widac_wire.c"
         "${CMAKE_CURRENT_LIST_DIR}/../../protocol/widac_jitter.c"
         "${CMAKE_CURRENT_LIST_DIR}/../../protocol/widac_frame_ring.c"
    INCLUDE_DIRS "." "${CMAKE_CURRENT_LIST_DIR}/../../protocol"
    REQUIRES usb_device_uac espressif__tinyusb esp_event esp_netif esp_wifi nvs_flash esp_timer
)
idf_component_set_property(main WHOLE_ARCHIVE ON)

if(WIDAC_ROLE STREQUAL "tx")
    if(NOT DEFINED WIDAC_AP_CHANNEL)
        set(WIDAC_AP_CHANNEL 6)
    endif()
    if(NOT WIDAC_AP_CHANNEL MATCHES "^(1|6|11)$")
        message(FATAL_ERROR "WIDAC_AP_CHANNEL must be 1, 6, or 11")
    endif()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE WIDAC_ROLE_TX=1)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE WIDAC_AP_CHANNEL=${WIDAC_AP_CHANNEL})
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE WIDAC_ROLE_TX=0)
endif()

set(UAC_COMPONENT_ROOT "${CMAKE_CURRENT_LIST_DIR}/../managed_components/espressif__usb_device_uac")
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
idf_component_get_property(UAC_COMPONENT_LIB espressif__usb_device_uac COMPONENT_LIB)
target_include_directories(${UAC_COMPONENT_LIB} BEFORE PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}"
    "${UAC_COMPONENT_ROOT}/tusb"
    "${UAC_COMPONENT_ROOT}/tusb_uac"
)

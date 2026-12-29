idf_component_register(SRCS "reporting.c" "serial_console.c" "serial_protocol.c" "app_main.c" "pairing_button.c" "zigbee_router.c" "zigbee_sensor.c" "router_health.c" "router_diagnostics.c" "zigbee_ota.c" "ota_image.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES sen6x esp-zigbee-lib esp_driver_gpio esp_timer esp_system esp_hw_support nvs_flash app_update)

idf_build_get_property(firmware_version PROJECT_VER)
# Zigbee OTA requires a numeric file version even for development builds.
if(firmware_version STREQUAL "nonvers.nonvers.nonvers")
    set(firmware_version "0.0.0")
endif()
if(NOT firmware_version MATCHES "^(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)$")
    message(FATAL_ERROR "Firmware version must be major.minor.patch")
endif()
set(version_major "${CMAKE_MATCH_1}")
set(version_minor "${CMAKE_MATCH_2}")
set(version_patch "${CMAKE_MATCH_3}")
foreach(part version_major version_minor version_patch)
    if(${${part}} GREATER 255)
        message(FATAL_ERROR "Firmware version components must fit in one byte")
    endif()
endforeach()
math(EXPR firmware_file_version "(${version_major} << 24) | (${version_minor} << 16) | (${version_patch} << 8)")
configure_file(firmware_version.h.in firmware_version.h @ONLY)
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

if(NOT CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE)
    message(FATAL_ERROR "Enable CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE for OTA startup validation")
endif()

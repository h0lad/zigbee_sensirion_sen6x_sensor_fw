cmake_minimum_required(VERSION 3.22)
project(sen6x_protocol_tests C)

enable_testing()
add_executable(sen6x_protocol_test
               sen6x_protocol_test.c
               ../components/sen6x/sen6x_protocol.c)
target_include_directories(sen6x_protocol_test PRIVATE ../components/sen6x/include)
target_compile_features(sen6x_protocol_test PRIVATE c_std_11)
target_compile_options(sen6x_protocol_test PRIVATE -Wall -Wextra -Werror -UNDEBUG)
target_link_libraries(sen6x_protocol_test PRIVATE m)
add_test(NAME sen6x_protocol COMMAND sen6x_protocol_test)

add_executable(sen6x_driver_test
               sen6x_driver_test.c
               ../components/sen6x/sen6x.c
               ../components/sen6x/sen6x_monitor.c
               ../components/sen6x/sen6x_protocol.c)
target_include_directories(sen6x_driver_test PRIVATE fakes ota_fakes ../components/sen6x/include)
target_compile_features(sen6x_driver_test PRIVATE c_std_11)
target_compile_options(sen6x_driver_test PRIVATE -Wall -Wextra -Werror -UNDEBUG)
target_link_libraries(sen6x_driver_test PRIVATE m)
add_test(NAME sen6x_driver COMMAND sen6x_driver_test)

add_executable(router_health_test router_health_test.c ../main/router_health.c)
target_include_directories(router_health_test PRIVATE ../main)
target_compile_features(router_health_test PRIVATE c_std_11)
target_compile_options(router_health_test PRIVATE -Wall -Wextra -Werror -UNDEBUG)
add_test(NAME router_health COMMAND router_health_test "${CMAKE_CURRENT_BINARY_DIR}/router-statistics.bin")

add_executable(ota_image_test ota_image_test.c ../main/ota_image.c)
target_include_directories(ota_image_test PRIVATE ../main)
target_compile_features(ota_image_test PRIVATE c_std_11)
target_compile_options(ota_image_test PRIVATE -Wall -Wextra -Werror -UNDEBUG)
add_test(NAME ota_image COMMAND ota_image_test)

set(firmware_id "v1.3.0-abcdef12")
set(zigbee_build_id "${firmware_id}")
set(firmware_file_version 16973824)
configure_file(../main/firmware_version.h.in firmware_version.h @ONLY)
add_executable(zigbee_ota_test zigbee_ota_test.c ../main/zigbee_ota.c ../main/ota_image.c)
add_executable(zigbee_sensor_test zigbee_sensor_test.c ../main/zigbee_sensor.c)
foreach(target zigbee_ota_test zigbee_sensor_test)
    target_include_directories(${target} PRIVATE ota_fakes fakes ../main
                               ../esp-zigbee-sdk/components/esp-zigbee-lib/include "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_features(${target} PRIVATE c_std_11)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Werror -Wno-unused-parameter -UNDEBUG)
endforeach()
target_include_directories(zigbee_sensor_test PRIVATE ../components/sen6x/include)
target_compile_options(zigbee_sensor_test PRIVATE -ffunction-sections)
target_link_options(zigbee_sensor_test PRIVATE -Wl,--gc-sections)
target_link_libraries(zigbee_sensor_test PRIVATE m)
add_test(NAME zigbee_sensor COMMAND zigbee_sensor_test)
foreach(scenario success rejections abort confirm rollback timeout queries 1 2 3 4 5)
    add_test(NAME zigbee_ota_${scenario} COMMAND zigbee_ota_test ${scenario})
endforeach()

add_executable(serial_protocol_test serial_protocol_test.c ../main/serial_protocol.c
               ../components/sen6x/sen6x_protocol.c ../components/sen6x/sen6x_monitor.c)
target_include_directories(serial_protocol_test PRIVATE fakes ota_fakes ../main ../components/sen6x/include
                           "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_features(serial_protocol_test PRIVATE c_std_11)
target_compile_options(serial_protocol_test PRIVATE -Wall -Wextra -Werror -UNDEBUG -ffunction-sections)
target_link_options(serial_protocol_test PRIVATE -Wl,--gc-sections)
target_link_libraries(serial_protocol_test PRIVATE m)
add_test(NAME serial_protocol COMMAND serial_protocol_test)

add_executable(reporting_test reporting_test.c ../main/reporting.c)
target_include_directories(reporting_test PRIVATE ../main ../components/sen6x/include)
target_compile_features(reporting_test PRIVATE c_std_11)
target_compile_options(reporting_test PRIVATE -Wall -Wextra -Werror -UNDEBUG)
target_link_libraries(reporting_test PRIVATE m)
add_test(NAME reporting COMMAND reporting_test)

add_executable(reporting_simulation reporting_simulation.c ../main/reporting.c)
target_include_directories(reporting_simulation PRIVATE ../main ../components/sen6x/include)
target_compile_features(reporting_simulation PRIVATE c_std_11)
target_compile_options(reporting_simulation PRIVATE -Wall -Wextra -Werror -UNDEBUG)
target_link_libraries(reporting_simulation PRIVATE m)
add_test(NAME reporting_simulation COMMAND reporting_simulation)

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
target_include_directories(sen6x_driver_test PRIVATE fakes ../components/sen6x/include)
target_compile_features(sen6x_driver_test PRIVATE c_std_11)
target_compile_options(sen6x_driver_test PRIVATE -Wall -Wextra -Werror -UNDEBUG)
target_link_libraries(sen6x_driver_test PRIVATE m)
add_test(NAME sen6x_driver COMMAND sen6x_driver_test)

add_executable(router_health_test router_health_test.c ../main/router_health.c)
target_include_directories(router_health_test PRIVATE ../main)
target_compile_features(router_health_test PRIVATE c_std_11)
target_compile_options(router_health_test PRIVATE -Wall -Wextra -Werror -UNDEBUG)
add_test(NAME router_health COMMAND router_health_test "${CMAKE_CURRENT_BINARY_DIR}/router-statistics.bin")

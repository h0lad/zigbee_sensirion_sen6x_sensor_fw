cmake_minimum_required(VERSION 3.22)

set(SUPPORTED_TARGETS esp32c6)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/esp-zigbee-sdk/components/esp-zigbee-lib")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sen6x_zigbee VERSION 1.3.0)

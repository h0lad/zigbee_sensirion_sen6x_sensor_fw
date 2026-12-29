cmake_minimum_required(VERSION 3.22)

set(SUPPORTED_TARGETS esp32c6)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/esp-zigbee-sdk/components/esp-zigbee-lib")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
if(NOT FIRMWARE_TAG)
    if(NOT "$ENV{CI_COMMIT_TAG}" STREQUAL "")
        set(FIRMWARE_TAG "$ENV{CI_COMMIT_TAG}")
    elseif("$ENV{GITHUB_REF}" MATCHES "^refs/tags/(.+)$")
        set(FIRMWARE_TAG "${CMAKE_MATCH_1}")
    else()
        execute_process(COMMAND git describe --tags --exact-match HEAD
                        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                        OUTPUT_VARIABLE FIRMWARE_TAG OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    endif()
endif()

if(FIRMWARE_TAG)
    if(NOT FIRMWARE_TAG MATCHES "^v?[0-9]+[.][0-9]+[.][0-9]+$")
        message(FATAL_ERROR "Expected a release tag like v1.4.0 or 1.4.0")
    endif()
    string(REGEX REPLACE "^v" "" PROJECT_VER "${FIRMWARE_TAG}")
else()
    set(PROJECT_VER "nonvers.nonvers.nonvers")
endif()

get_git_head_revision(ref commit "${CMAKE_CURRENT_SOURCE_DIR}")
if(DEFINED ENV{CI_COMMIT_SHA})
    set(commit "$ENV{CI_COMMIT_SHA}")
elseif(DEFINED ENV{GITHUB_SHA})
    set(commit "$ENV{GITHUB_SHA}")
endif()
string(SUBSTRING "${commit}" 0 8 short_hash)
string(LENGTH "${short_hash}" hash_length)
if(NOT hash_length EQUAL 8 OR NOT short_hash MATCHES "^[0-9a-f]+$")
    message(FATAL_ERROR "Firmware build requires a Git commit")
endif()
if(FIRMWARE_TAG)
    set(firmware_id "${FIRMWARE_TAG}-${short_hash}")
    string(SUBSTRING "${firmware_id}" 0 16 zigbee_build_id)
else()
    set(firmware_id "${PROJECT_VER}-${short_hash}")
    set(zigbee_build_id "nonvers-${short_hash}")
endif()
file(WRITE "${CMAKE_BINARY_DIR}/firmware_id.txt" "${firmware_id}\n")

project(sen6x_zigbee)

add_custom_target(firmware_bin ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_BINARY_DIR}/sen6x_zigbee.bin"
            "${CMAKE_BINARY_DIR}/sen6x-zigbee-esp32c6-${firmware_id}.app.bin"
    DEPENDS gen_project_binary
    VERBATIM)

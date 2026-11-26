cmake_minimum_required(VERSION 3.22)
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../components/campus_net"
    "${CMAKE_CURRENT_LIST_DIR}/../components/kiki_peripherals"
    "${CMAKE_CURRENT_LIST_DIR}/../components/dash_model"
    "${CMAKE_CURRENT_LIST_DIR}/../third_party/cjson")
set(COMPONENTS main)
# Every build gets its own version so relayed updates are easy to tell apart.
execute_process(COMMAND git describe --always --dirty WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/..
    OUTPUT_VARIABLE EXT_REV OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT EXT_REV)
    set(EXT_REV "local")
endif()
option(EXT_OTA_TEST_FAIL_BOOT "Extension rollback verification image; never a normal release" OFF)
if(EXT_OTA_TEST_FAIL_BOOT)
    set(PROJECT_VER "ext1-test-${EXT_REV}")
else()
    set(PROJECT_VER "ext1-${EXT_REV}")
endif()
set(EXT_OTA_BUILD_TAG "" CACHE STRING "Optional short label for an extension release")
if(EXT_OTA_BUILD_TAG AND NOT EXT_OTA_BUILD_TAG MATCHES "^[A-Za-z0-9_-]+$")
    message(FATAL_ERROR "EXT_OTA_BUILD_TAG must contain only letters, digits, '_' or '-'")
endif()
if(EXT_OTA_BUILD_TAG)
    string(APPEND PROJECT_VER "-${EXT_OTA_BUILD_TAG}")
endif()
string(SUBSTRING "${PROJECT_VER}" 0 31 PROJECT_VER)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(kiki_extension)

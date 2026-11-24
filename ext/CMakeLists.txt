cmake_minimum_required(VERSION 3.22)
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../components/campus_net"
    "${CMAKE_CURRENT_LIST_DIR}/../components/kiki_peripherals"
    "${CMAKE_CURRENT_LIST_DIR}/../components/dash_model"
    "${CMAKE_CURRENT_LIST_DIR}/../third_party/cjson")
set(COMPONENTS main)
set(PROJECT_VER "ext1-1")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(kiki_extension)

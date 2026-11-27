# ESP-IDF project for the ESP32-S3-RLCD-4.2.
#
#   . ~/esp/esp-idf/export.sh
#   cd apps/bms/port/esp32
#   idf.py set-target esp32s3
#   idf.py build flash monitor
#
# core/ and ui/ are pulled in from apps/bms unchanged - the same
# sources the host simulator builds.
cmake_minimum_required(VERSION 3.16)

# esp32kit shared C library (own repo). Override with the ESP32KIT_LIB_DIR environment variable.
if(DEFINED ENV{ESP32KIT_LIB_DIR})
    set(ESP32KIT_LIB_DIR "$ENV{ESP32KIT_LIB_DIR}")
else()
    set(ESP32KIT_LIB_DIR "${CMAKE_CURRENT_LIST_DIR}/../../../../lib/shared")
endif()

# lib/esp32/lier_esp: the TWAI link shared with the cooler.
# ${ESP32KIT_LIB_DIR}/idf: esp32kit_nvs and the other ESP-IDF components of the esp32kit lib.
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../../../../lib/esp32"
    "${ESP32KIT_LIB_DIR}/idf"
)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(lier_bms_scherm)

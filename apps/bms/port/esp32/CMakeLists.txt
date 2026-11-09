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

# lib/esp32/lier_esp: the TWAI link and NVS helpers shared with the cooler.
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../../../lib/esp32")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(lier_bms_scherm)

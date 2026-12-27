# Stand-alone WireGuard trial for the ESP32-S3 emulator; not part of the panel firmware.
cmake_minimum_required(VERSION 3.22)
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# The panel's own address takes the first entry; the library allows only one by default.
idf_build_set_property(COMPILE_DEFINITIONS "CONFIG_WIREGUARD_MAX_SRC_IPS=4" APPEND)
project(wireguard_trial)

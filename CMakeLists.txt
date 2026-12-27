cmake_minimum_required(VERSION 3.16.0)
set(EXTRA_COMPONENT_DIRS src)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# WireGuard: the panel's own address plus WIREGUARD_MAX_ROUTES networks.
idf_build_set_property(COMPILE_DEFINITIONS "CONFIG_WIREGUARD_MAX_SRC_IPS=5" APPEND)

# Embed the exact source revision in the image. CI builds use clean checkouts;
# local builds with tracked or untracked changes are marked dirty.
execute_process(
    COMMAND git rev-parse HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}"
    RESULT_VARIABLE APP_BUILD_ID_RESULT
    OUTPUT_VARIABLE APP_BUILD_ID
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
if(APP_BUILD_ID_RESULT EQUAL 0 AND APP_BUILD_ID MATCHES "^[0-9a-fA-F]+$")
    string(LENGTH "${APP_BUILD_ID}" APP_BUILD_ID_LENGTH)
    if(APP_BUILD_ID_LENGTH EQUAL 40)
        execute_process(
            COMMAND git status --porcelain
            WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}"
            OUTPUT_VARIABLE APP_BUILD_STATUS
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if(APP_BUILD_STATUS)
            string(APPEND APP_BUILD_ID "-dirty")
        endif()
    else()
        set(APP_BUILD_ID "unknown")
    endif()
else()
    set(APP_BUILD_ID "unknown")
endif()
add_compile_definitions(APP_BUILD_ID=\"${APP_BUILD_ID}\")

# Tagged release builds embed their exact tag (including -rc.N) in the
# firmware metadata. The checked-in header remains at the canonical project
# version for development and synchronization checks.
if(DEFINED APP_FW_VERSION_OVERRIDE)
    string(LENGTH "${APP_FW_VERSION_OVERRIDE}" APP_FW_VERSION_OVERRIDE_LENGTH)
    if(APP_FW_VERSION_OVERRIDE_LENGTH LESS 1 OR APP_FW_VERSION_OVERRIDE_LENGTH GREATER 32
       OR APP_FW_VERSION_OVERRIDE MATCHES "[^A-Za-z0-9.+-]")
        message(FATAL_ERROR "APP_FW_VERSION_OVERRIDE must contain 1–32 ASCII version characters")
    endif()
    add_compile_definitions(APP_FW_VERSION=\"${APP_FW_VERSION_OVERRIDE}\")
    set(APP_IMAGE_VERSION "${APP_FW_VERSION_OVERRIDE}")
else()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS include/walldisplay/app_config.h)
    file(STRINGS include/walldisplay/app_config.h APP_IMAGE_VERSION REGEX "^#define APP_FW_VERSION ")
    if(NOT APP_IMAGE_VERSION MATCHES "\"([^\"]+)\"")
        message(FATAL_ERROR "include/walldisplay/app_config.h does not define APP_FW_VERSION")
    endif()
    set(APP_IMAGE_VERSION "${CMAKE_MATCH_1}")
endif()

# The signed image description carries the same version, without the tag's "v".
# A panel reads it from a downloaded image before switching to it. The field
# holds 31 characters.
string(REGEX REPLACE "^v" "" PROJECT_VER "${APP_IMAGE_VERSION}")
string(LENGTH "${PROJECT_VER}" PROJECT_VER_LENGTH)
if(PROJECT_VER_LENGTH GREATER 31)
    message(FATAL_ERROR "The firmware version must fit in 31 characters without a leading v")
endif()

project(walldisplay)

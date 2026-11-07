cmake_minimum_required(VERSION 3.16)

# Locate ESP-IDF: prefer $IDF_PATH (set by export.sh), else fall back to the local install.
if(DEFINED ENV{IDF_PATH} AND NOT "$ENV{IDF_PATH}" STREQUAL "")
    set(IDF_PATH "$ENV{IDF_PATH}")
else()
    set(IDF_PATH "$ENV{HOME}/.espressif/v6.1/esp-idf")
    set(ENV{IDF_PATH} "${IDF_PATH}")
endif()

if(NOT EXISTS "${IDF_PATH}/tools/cmake/project.cmake")
    message(FATAL_ERROR
        "ESP-IDF not found at '${IDF_PATH}'.\n"
        "Run: source ~/.espressif/tools/activate_idf_v6.1.fish  (then idf.py build)")
endif()

include(${IDF_PATH}/tools/cmake/project.cmake)
project(bin_s3)

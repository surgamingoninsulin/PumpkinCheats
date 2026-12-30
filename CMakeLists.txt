cmake_minimum_required(VERSION 3.20)
project(PumpkinCheats LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static CRT: the mod must not depend on a specific VC++ redistributable version.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
add_compile_options(/Brepro)
add_link_options(/Brepro)

# PumpkinLoader's API is header-only: point this at a checkout of
# https://github.com/surgamingoninsulin/PumpkinLoader (default: the folder next to this one).
set(PUMPKINLOADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../PumpkinLoader" CACHE PATH "PumpkinLoader checkout")
if(NOT EXISTS "${PUMPKINLOADER_DIR}/include/PumpkinLoader/PumpkinLoader.h")
    message(FATAL_ERROR "PumpkinLoader headers not found in ${PUMPKINLOADER_DIR}/include - set -DPUMPKINLOADER_DIR=<path>")
endif()

add_library(PumpkinCheats SHARED PumpkinCheats.cpp)
target_compile_options(PumpkinCheats PRIVATE /W4 /permissive- /utf-8)
target_include_directories(PumpkinCheats PRIVATE "${PUMPKINLOADER_DIR}/include")

# build/mod/ holds the ready-to-install mod: PumpkinCheats.dll, mod.json, cheats.ini
set(MOD_DIR "${CMAKE_BINARY_DIR}/mod")
set_target_properties(PumpkinCheats PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${MOD_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${MOD_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${MOD_DIR}")
foreach(f mod.json cheats.ini)
    configure_file(${f} "${MOD_DIR}/${f}" COPYONLY)
endforeach()

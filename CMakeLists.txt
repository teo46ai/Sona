cmake_minimum_required(VERSION 3.21)

# Windows + vcpkg: FFmpeg is built only with the H.264 paths Sona uses (cmake/vcpkg-ports/ffmpeg).
# Back to the full vcpkg build: -DSONA_FFMPEG_FULL=ON. BEFORE project(): the vcpkg toolchain reads it at that point.
option(SONA_FFMPEG_FULL "Use the full vcpkg FFmpeg build" OFF)
if(CMAKE_HOST_WIN32 AND NOT SONA_FFMPEG_FULL)
    list(APPEND VCPKG_OVERLAY_PORTS "${CMAKE_CURRENT_LIST_DIR}/cmake/vcpkg-ports")
endif()
project(Telsiz LANGUAGES C CXX)

# SINGLE source of the client version. vcpkg.json "version-string" is kept equal by hand (prepare-release.ps1 checks).
# The sequence number increases with every release; the update system uses it to block downgrades.
set(SONA_VERSION "2.14.2" CACHE STRING "Sona client version (SemVer)")
set(SONA_RELEASE_SEQUENCE "4" CACHE STRING "Release sequence number (increases monotonically)")

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT DEFINED QT_QML_GENERATE_QMLLS_INI)
    set(QT_QML_GENERATE_QMLLS_INI ON)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(TELSIZ_BUILD_CLIENT "MasaÃ¼stÃ¼ istemcisini derle" ON)
option(TELSIZ_BUILD_SERVER "Sunucuyu derle (server/ klasÃ¶rÃ¼ varsa)" ON)
option(TELSIZ_BUILD_TESTS "Regresyon testlerini derle ve CTest'e ekle" ON)
if(TELSIZ_BUILD_TESTS)
    enable_testing()
endif()


# 16.3: link time optimization (LTO/IPO). Default OFF: the shipped binary does not change unless adopted by measurement
# (docs/ADVANCED_PERFORMANCE_PLAN.md §16.3). Only in Release/RelWithDebInfo and only for product/measurement targets
# marked with telsiz_enable_lto(); not applied to test, ASan and sanitizer targets. Prebuilt DLLs (Qt, FFmpeg, Opus,
# SpeexDSP) are out of scope.
option(TELSIZ_LTO "Release: LTO/IPO (urun ve olcum hedefleri)" OFF)
function(telsiz_enable_lto)
    if(NOT TELSIZ_LTO)
        return()
    endif()
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _ipo OUTPUT _ipo_msg LANGUAGES C CXX)
    if(NOT _ipo)
        message(WARNING "TELSIZ_LTO: derleyici desteklemiyor: ${_ipo_msg}")
        return()
    endif()
    foreach(t ${ARGN})
        if(TARGET ${t})
            set_property(TARGET ${t} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
            set_property(TARGET ${t} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE)
        endif()
    endforeach()
endfunction()

# Shared protocol headers (client + server)
add_library(telsiz_common INTERFACE)
target_include_directories(telsiz_common INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/common)

if(TELSIZ_BUILD_CLIENT)
    include(cmake/SonaUpdate.cmake)   # update trust root + shared sources
    if(WIN32)
        add_subdirectory(updater)
    endif()
    add_subdirectory(client)
endif()

if(TELSIZ_BUILD_SERVER AND NOT WIN32 AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/server/CMakeLists.txt)
    add_subdirectory(server)
endif()

option(TELSIZ_BUILD_TESTS "Regresyon testlerini derle ve CTest'e ekle" ON)
if(TELSIZ_BUILD_TESTS)
    enable_testing()
endif()

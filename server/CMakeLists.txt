# Telsiz server (Linux; Ubuntu 22.04+). Dependency: libasio-dev (headers only)
cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED PROJECT_NAME)
    # when the server/ directory is built on its own
    project(TelsizServer VERSION 1.0.0 LANGUAGES C CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    if(NOT CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE Release)
    endif()
endif()

find_path(ASIO_INCLUDE_DIR asio.hpp)
if(NOT ASIO_INCLUDE_DIR)
    message(FATAL_ERROR "asio not found: sudo apt install libasio-dev")
endif()
find_package(Threads REQUIRED)
# TLS 1.3 and secure random numbers: the system OpenSSL (3.5 LTS recommended). sudo apt install libssl-dev
find_package(OpenSSL 3.0 REQUIRED)

add_executable(telsiz-server
    src/main.cpp
    src/Server.cpp src/Server.h
    src/Tls.cpp src/Tls.h
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/crypto/AeadOpenSsl.cpp
    src/Config.h src/Storage.h src/StorageTypes.h src/Sqlite.h src/SqliteStore.h
)
target_include_directories(telsiz-server PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common ${ASIO_INCLUDE_DIR})
target_compile_definitions(telsiz-server PRIVATE ASIO_STANDALONE ASIO_NO_DEPRECATED)
target_compile_features(telsiz-server PRIVATE cxx_std_20)
target_compile_options(telsiz-server PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(telsiz-server PRIVATE Threads::Threads OpenSSL::SSL OpenSSL::Crypto)
# Optional LTO (OFF by default; install.sh does not enable it). GCC 11 (Ubuntu 22.04) supports -flto=auto.
option(TELSIZ_LTO "Release: LTO/IPO" OFF)
if(TELSIZ_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _sona_ipo OUTPUT _sona_ipo_msg)
    if(_sona_ipo)
        set_property(TARGET telsiz-server PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
    else()
        message(WARNING "TELSIZ_LTO: desteklenmiyor: ${_sona_ipo_msg}")
    endif()
endif()

# Presentation conversion (needs LibreOffice and poppler at run time). Off by default.
option(SONA_ENABLE_PRESENTATION "Build PPTX/PDF presentation conversion" OFF)
if(SONA_ENABLE_PRESENTATION)
    target_sources(telsiz-server PRIVATE src/ServerPresentation.cpp)
    target_compile_definitions(telsiz-server PRIVATE SONA_PRESENTATION)
endif()

# SQLite (WAL) storage back end — EXPERIMENTAL, selected with "storage = sqlite" (default: flat files).
# The official amalgamation under third_party/sqlite (version/hash: third_party/sqlite/VERSION) is linked statically:
# header and runtime version come from the same source. OFF: the server builds as before.
# Turns OFF automatically without the third-party folder (only common+server copied): old install commands keep working.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/sqlite/sqlite3.c)
    set(_sona_sqlite_default ON)
else()
    set(_sona_sqlite_default OFF)
    message(STATUS "third_party/sqlite missing: SQLite backend not built (file backend only)")
endif()
option(SONA_SQLITE "SQLite (WAL) depolama arka ucunu derle" ${_sona_sqlite_default})
if(SONA_SQLITE)
    enable_language(C)
    add_library(sona_sqlite STATIC ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/sqlite/sqlite3.c)
    target_include_directories(sona_sqlite PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/sqlite)
    target_compile_definitions(sona_sqlite PRIVATE
        SQLITE_THREADSAFE=2 SQLITE_DEFAULT_FOREIGN_KEYS=1 SQLITE_DQS=0 SQLITE_OMIT_LOAD_EXTENSION
        SQLITE_DEFAULT_WAL_SYNCHRONOUS=1 SQLITE_OMIT_DEPRECATED SQLITE_OMIT_SHARED_CACHE)
    target_compile_options(sona_sqlite PRIVATE -w)   # third-party source: warnings suppressed
    set_target_properties(sona_sqlite PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_link_libraries(telsiz-server PRIVATE sona_sqlite)
    target_compile_definitions(telsiz-server PRIVATE SONA_WITH_SQLITE)
endif()

install(TARGETS telsiz-server RUNTIME DESTINATION bin)

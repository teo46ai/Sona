# SonaUpdater: standalone updater without Qt (Windows only). Static CRT; system DLLs only.
add_executable(SonaUpdater WIN32 SonaUpdater.cpp Install.cpp Install.h)
set_target_properties(SonaUpdater PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_include_directories(SonaUpdater PRIVATE ${CMAKE_BINARY_DIR}/generated)
sona_add_update_core(SonaUpdater)
if(WIN32)   # file properties (product name, publisher, version)
    string(REPLACE "." "," SONA_VERSION_COMMAS "${SONA_VERSION}")
    configure_file(updater.rc.in ${CMAKE_BINARY_DIR}/generated/updater.rc @ONLY)
    target_sources(SonaUpdater PRIVATE ${CMAKE_BINARY_DIR}/generated/updater.rc)
endif()
target_compile_definitions(SonaUpdater PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _WIN32_WINNT=0x0A00
    _CRT_SECURE_NO_WARNINGS)
target_link_libraries(SonaUpdater PRIVATE user32 shell32 advapi32)
if(MSVC)
    target_compile_options(SonaUpdater PRIVATE /utf-8 /W3 /permissive- /Zc:__cplusplus)
    # statically linked system DLLs load from System32 only (DLL planting into the application folder)
    target_link_options(SonaUpdater PRIVATE /DEPENDENTLOADFLAG:0x800)
endif()

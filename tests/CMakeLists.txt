# =============================================================================
#  Regression tests (CTest)
#  Added from the end of client/CMakeLists.txt with add_subdirectory; Qt/FFmpeg/Opus
#  targets and variables come from the parent scope.
# =============================================================================

set(TELSIZ_TESTS_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(TELSIZ_CLIENT_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../client/src)
set(TELSIZ_ALL_TESTS "")

function(telsiz_test name)
    cmake_parse_arguments(T "" "TIMEOUT" "SOURCES;LIBS" ${ARGN})
    add_executable(${name} ${T_SOURCES})
    target_include_directories(${name} PRIVATE ${TELSIZ_CLIENT_SRC} ${TELSIZ_TESTS_DIR}/../common ${SONA_GEN_DIR})
    target_link_libraries(${name} PRIVATE ${T_LIBS})
    set_target_properties(${name} PROPERTIES AUTOMOC ON CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    if(MSVC)
        target_compile_definitions(${name} PRIVATE _USE_MATH_DEFINES)
        target_compile_options(${name} PRIVATE /utf-8 /Zc:__cplusplus)
    endif()
    add_test(NAME ${name} COMMAND ${name})
    if(T_TIMEOUT)
        set_tests_properties(${name} PROPERTIES TIMEOUT ${T_TIMEOUT})
    endif()
    set(TELSIZ_ALL_TESTS ${TELSIZ_ALL_TESTS} ${name} PARENT_SCOPE)
endfunction()

# UDP media protection: with the platform's AEAD backend (Windows CNG, OpenSSL elsewhere)
if(WIN32)
    telsiz_test(test_media_crypto
        SOURCES ${TELSIZ_TESTS_DIR}/test_media_crypto.cpp
                ${TELSIZ_TESTS_DIR}/../common/crypto/AeadCng.cpp
        LIBS bcrypt)
else()
    find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto)
    telsiz_test(test_media_crypto
        SOURCES ${TELSIZ_TESTS_DIR}/test_media_crypto.cpp
                ${TELSIZ_TESTS_DIR}/../common/crypto/AeadOpenSsl.cpp
        LIBS OpenSSL::Crypto)
endif()

# Client TLS rules: against local Python TLS servers (needs python 'cryptography')
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_executable(secure_socket_probe ${TELSIZ_TESTS_DIR}/secure_socket_probe.cpp ${TELSIZ_CLIENT_SRC}/net/SecureSocket.cpp)
    target_include_directories(secure_socket_probe PRIVATE ${TELSIZ_CLIENT_SRC})
    target_link_libraries(secure_socket_probe PRIVATE Qt6::Core Qt6::Network)
    set_target_properties(secure_socket_probe PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    if(MSVC)
        target_compile_options(secure_socket_probe PRIVATE /utf-8 /Zc:__cplusplus)
    endif()
    add_test(NAME test_secure_socket
             COMMAND ${Python3_EXECUTABLE} ${TELSIZ_TESTS_DIR}/secure_socket_test.py $<TARGET_FILE:secure_socket_probe>)
    set_tests_properties(test_secure_socket PROPERTIES TIMEOUT 120)
    set(TELSIZ_ALL_TESTS ${TELSIZ_ALL_TESTS} test_secure_socket)
endif()

# Manually run crypto cost measurement (not in ctest)
add_executable(bench_crypto ${TELSIZ_TESTS_DIR}/bench_crypto.cpp
    $<IF:$<BOOL:${WIN32}>,${TELSIZ_TESTS_DIR}/../common/crypto/AeadCng.cpp,${TELSIZ_TESTS_DIR}/../common/crypto/AeadOpenSsl.cpp>)
target_include_directories(bench_crypto PRIVATE ${TELSIZ_TESTS_DIR}/../common)
target_link_libraries(bench_crypto PRIVATE $<IF:$<BOOL:${WIN32}>,bcrypt,OpenSSL::Crypto>)
set_target_properties(bench_crypto PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
if(MSVC)
    target_compile_options(bench_crypto PRIVATE /utf-8)
endif()

telsiz_test(test_voice_filters
    SOURCES ${TELSIZ_TESTS_DIR}/test_voice_filters.cpp
            ${TELSIZ_CLIENT_SRC}/audio/VoiceFilters.cpp
    LIBS Qt6::Core)

telsiz_test(test_audio_pipeline
    SOURCES ${TELSIZ_TESTS_DIR}/test_audio_pipeline.cpp
            ${TELSIZ_CLIENT_SRC}/audio/JitterBuffer.cpp
    LIBS Qt6::Core ${TELSIZ_OPUS_TARGET})

# Link preview: URL/address policy + HTML/oEmbed parsers; no network
telsiz_test(test_link_policy
    SOURCES ${TELSIZ_TESTS_DIR}/test_link_policy.cpp
    LIBS Qt6::Core Qt6::Network
    TIMEOUT 120)

# Downloaded file policy: risky extension + Windows device name/ADS; no network or disk
telsiz_test(test_file_policy
    SOURCES ${TELSIZ_TESTS_DIR}/test_file_policy.cpp
    LIBS Qt6::Core
    TIMEOUT 60)

telsiz_test(test_link_fetch
    SOURCES ${TELSIZ_TESTS_DIR}/test_link_fetch.cpp ${TELSIZ_CLIENT_SRC}/app/linkpreview/SafeFetcher.cpp
    LIBS Qt6::Core Qt6::Network
    TIMEOUT 180)
target_compile_definitions(test_link_fetch PRIVATE TELSIZ_LINKPREVIEW_TEST TELSIZ_TESTS_DIR_STR="${TELSIZ_TESTS_DIR}")

telsiz_test(test_connection_file
    SOURCES ${TELSIZ_TESTS_DIR}/test_connection_file.cpp ${TELSIZ_CLIENT_SRC}/app/ConnectionFile.cpp
    LIBS Qt6::Core Qt6::Network
    TIMEOUT 30)

telsiz_test(test_share_highlight
    SOURCES ${TELSIZ_TESTS_DIR}/test_share_highlight.cpp ${TELSIZ_CLIENT_SRC}/platform/ShareHighlight.cpp
    LIBS Qt6::Core Qt6::Gui
    TIMEOUT 30)
if(WIN32)
    target_link_libraries(test_share_highlight PRIVATE user32 gdi32 dwmapi)
endif()

telsiz_test(test_open_forwarding
    SOURCES ${TELSIZ_TESTS_DIR}/test_open_forwarding.cpp ${TELSIZ_CLIENT_SRC}/app/SingleInstance.cpp
    LIBS Qt6::Core Qt6::Network
    TIMEOUT 30)
if(WIN32)
    target_link_libraries(test_open_forwarding PRIVATE user32)
endif()

telsiz_test(test_link_service
    SOURCES ${TELSIZ_TESTS_DIR}/test_link_service.cpp ${TELSIZ_CLIENT_SRC}/app/linkpreview/SafeFetcher.cpp
            ${TELSIZ_CLIENT_SRC}/app/linkpreview/PreviewService.cpp ${TELSIZ_CLIENT_SRC}/app/Settings.cpp ${TELSIZ_CLIENT_SRC}/app/SecureStore.cpp
    LIBS Qt6::Core Qt6::Gui Qt6::Network
    TIMEOUT 240)
target_compile_definitions(test_link_service PRIVATE TELSIZ_LINKPREVIEW_TEST TELSIZ_TESTS_DIR_STR="${TELSIZ_TESTS_DIR}")
if(WIN32)
    target_link_libraries(test_link_service PRIVATE crypt32)
endif()

telsiz_test(test_ui_models
    SOURCES ${TELSIZ_TESTS_DIR}/test_ui_models.cpp
            ${TELSIZ_CLIENT_SRC}/app/Models.cpp
            ${TELSIZ_CLIENT_SRC}/app/ChatFormat.cpp
    LIBS Qt6::Core)

# it. 24.9: long messages, code blocks, highlighter, u32 strings
telsiz_test(test_long_message
    SOURCES ${TELSIZ_TESTS_DIR}/test_long_message.cpp
            ${TELSIZ_CLIENT_SRC}/app/ChatFormat.cpp
            ${TELSIZ_CLIENT_SRC}/app/CodeTools.cpp
    LIBS Qt6::Core Qt6::Gui Qt6::Quick
    TIMEOUT 60)

# E3-lite: shared history merge (pure, Qt Core)
telsiz_test(test_history_merge
    SOURCES ${TELSIZ_TESTS_DIR}/test_history_merge.cpp
            ${TELSIZ_CLIENT_SRC}/app/Models.cpp
            ${TELSIZ_CLIENT_SRC}/app/ChatFormat.cpp
    LIBS Qt6::Core)

telsiz_test(test_image_decode
    SOURCES ${TELSIZ_TESTS_DIR}/test_image_decode.cpp
    LIBS Qt6::Gui)

telsiz_test(test_image_store
    SOURCES ${TELSIZ_TESTS_DIR}/test_image_store.cpp
            ${TELSIZ_CLIENT_SRC}/app/ImageProviders.cpp
    LIBS Qt6::Quick Qt6::Svg Qt6::Gui Qt6::Core)

telsiz_test(test_protocol_fuzz
    SOURCES ${TELSIZ_TESTS_DIR}/fuzz_protocol.cpp
            ${TELSIZ_CLIENT_SRC}/audio/JitterBuffer.cpp
    LIBS ""
    TIMEOUT 120)

telsiz_test(test_media_transport
    SOURCES ${TELSIZ_TESTS_DIR}/test_media_transport.cpp
            ${TELSIZ_CLIENT_SRC}/net/MediaTransport.cpp
            ${TELSIZ_CLIENT_SRC}/platform/Platform.cpp
            $<IF:$<BOOL:${WIN32}>,${TELSIZ_TESTS_DIR}/../common/crypto/AeadCng.cpp,${TELSIZ_TESTS_DIR}/../common/crypto/AeadOpenSsl.cpp>
    LIBS $<IF:$<BOOL:${WIN32}>,bcrypt,OpenSSL::Crypto>
    TIMEOUT 60)
if(WIN32)
    target_link_libraries(test_media_transport PRIVATE ws2_32 qwave winmm dwmapi dxgi d3d11 user32)
    target_compile_definitions(test_media_transport PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
else()
    target_link_libraries(test_media_transport PRIVATE pthread)
endif()

telsiz_test(test_transport_close
    SOURCES ${TELSIZ_TESTS_DIR}/test_transport_close.cpp
            ${TELSIZ_CLIENT_SRC}/net/MediaTransport.cpp
            ${TELSIZ_CLIENT_SRC}/platform/Platform.cpp
            $<IF:$<BOOL:${WIN32}>,${TELSIZ_TESTS_DIR}/../common/crypto/AeadCng.cpp,${TELSIZ_TESTS_DIR}/../common/crypto/AeadOpenSsl.cpp>
    LIBS $<IF:$<BOOL:${WIN32}>,bcrypt,OpenSSL::Crypto>
    TIMEOUT 120)
if(WIN32)
    target_link_libraries(test_transport_close PRIVATE ws2_32 qwave winmm dwmapi dxgi d3d11 user32)
    target_compile_definitions(test_transport_close PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
else()
    target_link_libraries(test_transport_close PRIVATE pthread)
endif()

telsiz_test(test_perf_monitor
    SOURCES ${TELSIZ_TESTS_DIR}/test_perf_monitor.cpp
            ${TELSIZ_CLIENT_SRC}/perf/PerfHealth.cpp
            ${TELSIZ_CLIENT_SRC}/perf/PerfCollector.cpp
    LIBS ""
    TIMEOUT 60)
if(NOT WIN32)
    target_link_libraries(test_perf_monitor PRIVATE pthread)
endif()

telsiz_test(test_adaptive_policy
    SOURCES ${TELSIZ_TESTS_DIR}/test_adaptive_policy.cpp
            ${TELSIZ_CLIENT_SRC}/adaptive/AdaptivePolicy.cpp
            ${TELSIZ_CLIENT_SRC}/perf/PerfHealth.cpp
            ${TELSIZ_CLIENT_SRC}/perf/PerfCollector.cpp
    LIBS ""
    TIMEOUT 60)
if(NOT WIN32)
    target_link_libraries(test_adaptive_policy PRIVATE pthread)
endif()

telsiz_test(test_quality_controller
    SOURCES ${TELSIZ_TESTS_DIR}/test_quality_controller.cpp
    LIBS ""
    TIMEOUT 60)

# Presentation pre-checker (server header, no Qt; ZIP bytes generated in the test)
telsiz_test(test_presentation_check
    SOURCES ${TELSIZ_TESTS_DIR}/test_presentation_check.cpp
    LIBS ""
    TIMEOUT 120)
target_include_directories(test_presentation_check PRIVATE ${TELSIZ_TESTS_DIR}/../server/src)

# Conversion child process isolation (Landlock/seccomp/rlimit): needs a real kernel, Linux only
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    telsiz_test(test_child_sandbox
        SOURCES ${TELSIZ_TESTS_DIR}/test_child_sandbox.cpp
        LIBS ""
        TIMEOUT 120)
    target_include_directories(test_child_sandbox PRIVATE ${TELSIZ_TESTS_DIR}/../server/src)
    target_link_libraries(test_child_sandbox PRIVATE pthread)
endif()

telsiz_test(test_recovery_policy
    SOURCES ${TELSIZ_TESTS_DIR}/test_recovery_policy.cpp
            ${TELSIZ_CLIENT_SRC}/healing/RecoveryPolicy.cpp
    LIBS ""
    TIMEOUT 60)
if(NOT WIN32)
    target_link_libraries(test_recovery_policy PRIVATE pthread)
endif()

telsiz_test(test_resource_policy
    SOURCES ${TELSIZ_TESTS_DIR}/test_resource_policy.cpp
            ${TELSIZ_CLIENT_SRC}/resource/ResourcePolicy.cpp
    LIBS ""
    TIMEOUT 60)
if(NOT WIN32)
    target_link_libraries(test_resource_policy PRIVATE pthread)
endif()

# E1: RuntimeCoordinator with a fake Host (no Qt; three policies + perf collector)
telsiz_test(test_runtime_coordinator
    SOURCES ${TELSIZ_TESTS_DIR}/test_runtime_coordinator.cpp
            ${TELSIZ_CLIENT_SRC}/runtime/RuntimeCoordinator.cpp
            ${TELSIZ_CLIENT_SRC}/adaptive/AdaptivePolicy.cpp
            ${TELSIZ_CLIENT_SRC}/healing/RecoveryPolicy.cpp
            ${TELSIZ_CLIENT_SRC}/resource/ResourcePolicy.cpp
            ${TELSIZ_CLIENT_SRC}/perf/PerfHealth.cpp
            ${TELSIZ_CLIENT_SRC}/perf/PerfCollector.cpp
    LIBS ""
    TIMEOUT 60)
if(NOT WIN32)
    target_link_libraries(test_runtime_coordinator PRIVATE pthread)
endif()

# E2: ReceiverSet with a fake receiver (no Qt). NOT PROOF of real decoder safety; see the test header
telsiz_test(test_receiver_set
    SOURCES ${TELSIZ_TESTS_DIR}/test_receiver_set.cpp
    LIBS ""
    TIMEOUT 60)
target_include_directories(test_receiver_set PRIVATE ${TELSIZ_CLIENT_SRC})
if(NOT WIN32)
    target_link_libraries(test_receiver_set PRIVATE pthread)
endif()

if(WIN32)
    set(TELSIZ_SYSSTATS_SRC ${TELSIZ_CLIENT_SRC}/perf/SystemStats_win.cpp)
else()
    set(TELSIZ_SYSSTATS_SRC ${TELSIZ_CLIENT_SRC}/perf/SystemStats_linux.cpp)
endif()
telsiz_test(test_system_stats
    SOURCES ${TELSIZ_TESTS_DIR}/test_system_stats.cpp
            ${TELSIZ_SYSSTATS_SRC}
    LIBS ""
    TIMEOUT 60)
if(WIN32)
    target_link_libraries(test_system_stats PRIVATE dxgi)
    target_compile_definitions(test_system_stats PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
else()
    target_link_libraries(test_system_stats PRIVATE pthread)
endif()

telsiz_test(test_activity_scan
    SOURCES ${TELSIZ_TESTS_DIR}/test_activity_scan.cpp
    LIBS "")
target_include_directories(test_activity_scan PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../server/src)
set_tests_properties(test_activity_scan PROPERTIES TIMEOUT 60)

telsiz_test(test_activity_package
    SOURCES ${TELSIZ_TESTS_DIR}/test_activity_package.cpp
            ${TELSIZ_CLIENT_SRC}/app/ActivityPackage.cpp
    LIBS Qt6::Core
    TIMEOUT 60)

# Limits of the separate activity environment (offscreen, synthetic packages)
telsiz_test(test_activity_host
    SOURCES ${TELSIZ_TESTS_DIR}/test_activity_host.cpp
            ${TELSIZ_CLIENT_SRC}/app/ActivityHost.cpp ${TELSIZ_CLIENT_SRC}/app/Fonts.cpp
            ${TELSIZ_CLIENT_SRC}/app/ActivityHost.h
    LIBS Qt6::Quick Qt6::QuickControls2 Qt6::Widgets Qt6::Network
    TIMEOUT 60)

telsiz_test(test_receiver_limits
    SOURCES ${TELSIZ_TESTS_DIR}/test_receiver_limits.cpp
            ${TELSIZ_CLIENT_SRC}/video/StreamReceiver.cpp
            ${TELSIZ_CLIENT_SRC}/platform/Platform.cpp
    LIBS Qt6::Gui Qt6::Multimedia Qt6::Core ${TELSIZ_FFMPEG_TARGET}
    TIMEOUT 60)

telsiz_test(test_video_recovery
    SOURCES ${TELSIZ_TESTS_DIR}/test_video_recovery.cpp
            ${TELSIZ_CLIENT_SRC}/video/StreamReceiver.cpp
            ${TELSIZ_CLIENT_SRC}/platform/Platform.cpp
    LIBS Qt6::Gui Qt6::Multimedia Qt6::Core ${TELSIZ_FFMPEG_TARGET}
    TIMEOUT 120)

# R1 copy-free presentation source lifetime (hardware + software decoder; hold, render race, window, destruction)
telsiz_test(test_receiver_lifetime
    SOURCES ${TELSIZ_TESTS_DIR}/test_receiver_lifetime.cpp
            ${TELSIZ_CLIENT_SRC}/video/StreamReceiver.cpp
            ${TELSIZ_CLIENT_SRC}/platform/Platform.cpp
    LIBS Qt6::Gui Qt6::Multimedia Qt6::Core ${TELSIZ_FFMPEG_TARGET}
    TIMEOUT 180)

if(WIN32)
    foreach(t test_receiver_limits test_video_recovery test_receiver_lifetime)
        target_link_libraries(${t} PRIVATE d3d11 dxgi dwmapi winmm ws2_32 user32 gdi32 ole32 shell32)
    endforeach()
elseif(TARGET X11::X11)
    foreach(t test_receiver_limits test_video_recovery test_receiver_lifetime)
        target_link_libraries(${t} PRIVATE X11::X11 X11::Xext X11::Xfixes X11::Xrandr pthread dl m)
    endforeach()
endif()

# The same lifetime test with MSVC AddressSanitizer (StreamReceiver instrumented too). Qt/FFmpeg DLLs are not instrumented;
# CRT heap allocations (av_malloc included) are caught by ASan and freed memory is quarantined.
if(MSVC)
    get_filename_component(_msvc_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    if(EXISTS "${_msvc_bin}/clang_rt.asan_dynamic-x86_64.dll")
        telsiz_test(test_receiver_lifetime_asan
            SOURCES ${TELSIZ_TESTS_DIR}/test_receiver_lifetime.cpp
                    ${TELSIZ_CLIENT_SRC}/video/StreamReceiver.cpp
                    ${TELSIZ_CLIENT_SRC}/platform/Platform.cpp
            LIBS Qt6::Gui Qt6::Multimedia Qt6::Core ${TELSIZ_FFMPEG_TARGET}
            TIMEOUT 300)
        target_link_libraries(test_receiver_lifetime_asan PRIVATE d3d11 dxgi dwmapi winmm ws2_32 user32 gdi32 ole32 shell32)
        target_compile_options(test_receiver_lifetime_asan PRIVATE /fsanitize=address /Zi)
        target_link_options(test_receiver_lifetime_asan PRIVATE /INCREMENTAL:NO /DEBUG)
        # Activity environment: the same boundary test with ASan (engine/window lifetime)
        telsiz_test(test_activity_host_asan
            SOURCES ${TELSIZ_TESTS_DIR}/test_activity_host.cpp
                    ${TELSIZ_CLIENT_SRC}/app/ActivityHost.cpp ${TELSIZ_CLIENT_SRC}/app/Fonts.cpp
                    ${TELSIZ_CLIENT_SRC}/app/ActivityHost.h
            LIBS Qt6::Quick Qt6::QuickControls2 Qt6::Widgets Qt6::Network
            TIMEOUT 120)
        target_compile_options(test_activity_host_asan PRIVATE /fsanitize=address /Zi)
        target_link_options(test_activity_host_asan PRIVATE /INCREMENTAL:NO /DEBUG)
        set(TELSIZ_ASAN_BIN "${_msvc_bin}")
    endif()
endif()

# ---------------------------------------------------------------- audio engine
# Qt-free audio core: the SAME AudioEngine sources as production (no copy).
# Used by test_audio_engine (CTest) and bench_audio (manually run benchmark).
add_library(telsiz_audio_core STATIC
    ${TELSIZ_CLIENT_SRC}/audio/AudioEngine.cpp
    ${TELSIZ_CLIENT_SRC}/audio/SoundSynth.cpp
    ${TELSIZ_CLIENT_SRC}/audio/JitterBuffer.cpp
    ${TELSIZ_CLIENT_SRC}/audio/NoiseSuppressor.cpp
    ${TELSIZ_CLIENT_SRC}/audio/VoiceFilters.cpp
    ${TELSIZ_CLIENT_SRC}/audio/miniaudio_impl.c
    ${TELSIZ_CLIENT_SRC}/platform/Platform.cpp)
target_include_directories(telsiz_audio_core PUBLIC
    ${TELSIZ_CLIENT_SRC} ${TELSIZ_CLIENT_SRC}/audio ${TELSIZ_TESTS_DIR}/../common ${miniaudio_SOURCE_DIR})
target_link_libraries(telsiz_audio_core PUBLIC ${TELSIZ_OPUS_TARGET})
target_compile_definitions(telsiz_audio_core PRIVATE
    MA_NO_ENCODING MA_NO_GENERATION MA_NO_RESOURCE_MANAGER MA_NO_NODE_GRAPH MA_NO_ENGINE)
set_target_properties(telsiz_audio_core PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
if(TELSIZ_SPEEX_TARGET)
    target_link_libraries(telsiz_audio_core PUBLIC ${TELSIZ_SPEEX_TARGET})
    target_compile_definitions(telsiz_audio_core PUBLIC TELSIZ_HAVE_SPEEXDSP)
endif()
if(TELSIZ_RNNOISE)
    target_link_libraries(telsiz_audio_core PUBLIC rnnoise)
    target_compile_definitions(telsiz_audio_core PUBLIC TELSIZ_HAVE_RNNOISE)
endif()
if(WIN32)
    target_compile_definitions(telsiz_audio_core PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
    target_link_libraries(telsiz_audio_core PUBLIC winmm ole32 user32 dwmapi dxgi d3d11 psapi ws2_32)
    if(MSVC)
        target_compile_options(telsiz_audio_core PRIVATE /utf-8 /Zc:__cplusplus)
    endif()
else()
    target_link_libraries(telsiz_audio_core PUBLIC pthread dl m)
endif()

telsiz_test(test_audio_engine
    SOURCES ${TELSIZ_TESTS_DIR}/test_audio_engine.cpp
    LIBS telsiz_audio_core
    TIMEOUT 1200)  # ~10 min with the A-09 simulations + aeccausal; a time limit, not a threshold

# Self-Healing H1/H2 + real AudioEngine (null backend; does not touch a real audio device)
telsiz_test(test_healing_audio
    SOURCES ${TELSIZ_TESTS_DIR}/test_healing_audio.cpp
            ${TELSIZ_CLIENT_SRC}/healing/RecoveryPolicy.cpp
    LIBS telsiz_audio_core
    TIMEOUT 180)

# Benchmark: not added to CTest (time and machine dependent); run by scripts/bench-audio.py.
add_executable(bench_audio ${TELSIZ_TESTS_DIR}/bench_audio.cpp
    ${TELSIZ_CLIENT_SRC}/perf/PerfHealth.cpp ${TELSIZ_CLIENT_SRC}/perf/PerfCollector.cpp ${TELSIZ_SYSSTATS_SRC})
target_include_directories(bench_audio PRIVATE ${TELSIZ_TESTS_DIR})
target_compile_definitions(bench_audio PRIVATE TELSIZ_PERFPROBE)
target_link_libraries(bench_audio PRIVATE telsiz_audio_core)
set_target_properties(bench_audio PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
if(MSVC)
    target_compile_options(bench_audio PRIVATE /utf-8 /Zc:__cplusplus)
    target_compile_definitions(bench_audio PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _USE_MATH_DEFINES)
endif()

# ---------------------------------------------------------------- video path benchmark (manual, Windows)
# Production StreamSender/CaptureWin/StreamReceiver sources (no copy) + real GPU; not added to CTest.
if(WIN32)
    # Synthetic game-like CPU load (run manually, not in CTest): scripts/bench-gamemode.py
    add_executable(game_sim ${TELSIZ_TESTS_DIR}/game_sim.cpp)
    target_link_libraries(game_sim PRIVATE winmm)
    set_target_properties(game_sim PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    target_compile_options(game_sim PRIVATE /utf-8 /Zc:__cplusplus)

    add_executable(bench_video
        ${TELSIZ_TESTS_DIR}/bench_video.cpp
        ${TELSIZ_CLIENT_SRC}/video/StreamSender.cpp
        ${TELSIZ_CLIENT_SRC}/video/StreamReceiver.cpp
        ${TELSIZ_CLIENT_SRC}/video/CaptureWin.cpp
        ${TELSIZ_CLIENT_SRC}/platform/Platform.cpp
        ${TELSIZ_CLIENT_SRC}/perf/PerfHealth.cpp ${TELSIZ_CLIENT_SRC}/perf/PerfCollector.cpp ${TELSIZ_SYSSTATS_SRC}
        ${TELSIZ_CLIENT_SRC}/adaptive/AdaptivePolicy.cpp)
    target_include_directories(bench_video PRIVATE ${TELSIZ_CLIENT_SRC} ${TELSIZ_TESTS_DIR}/../common ${TELSIZ_TESTS_DIR})
    target_link_libraries(bench_video PRIVATE telsiz_audio_core Qt6::Gui Qt6::Multimedia Qt6::Core ${TELSIZ_FFMPEG_TARGET}
        d3d11 dxgi dwmapi winmm ws2_32 user32 gdi32 ole32 shell32 pdh psapi dbghelp)
    set_target_properties(bench_video PROPERTIES AUTOMOC ON CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    target_compile_options(bench_video PRIVATE /utf-8 /Zc:__cplusplus /Zi)
    target_link_options(bench_video PRIVATE /DEBUG /OPT:REF /OPT:ICF)   # PDB: crash stack trace (benchCrashFilter)
    # TELSIZ_CAPTURE_SYNTHETIC: only in this binary, a synthetic GPU capture source that does not use the screen
    target_compile_definitions(bench_video PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 TELSIZ_CAPTURE_SYNTHETIC)

    # Adaptive Engine ceiling + real StreamSender (synthetic GPU source, x264). Needs GPU/D3D11 device; else skipped (exit 2).
    add_executable(test_adaptive_sender
        ${TELSIZ_TESTS_DIR}/test_adaptive_sender.cpp
        ${TELSIZ_CLIENT_SRC}/video/StreamSender.cpp
        ${TELSIZ_CLIENT_SRC}/video/CaptureWin.cpp
        ${TELSIZ_CLIENT_SRC}/platform/Platform.cpp)
    target_include_directories(test_adaptive_sender PRIVATE ${TELSIZ_CLIENT_SRC} ${TELSIZ_TESTS_DIR}/../common)
    target_link_libraries(test_adaptive_sender PRIVATE Qt6::Gui Qt6::Core ${TELSIZ_FFMPEG_TARGET}
        d3d11 dxgi dwmapi winmm ws2_32 user32 gdi32 ole32 shell32 pdh psapi)
    set_target_properties(test_adaptive_sender PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    target_compile_options(test_adaptive_sender PRIVATE /utf-8 /Zc:__cplusplus)
    target_compile_definitions(test_adaptive_sender PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 TELSIZ_CAPTURE_SYNTHETIC)
    add_test(NAME test_adaptive_sender COMMAND test_adaptive_sender)
    set_tests_properties(test_adaptive_sender PROPERTIES TIMEOUT 120)
    set(TELSIZ_ALL_TESTS ${TELSIZ_ALL_TESTS} test_adaptive_sender)

    # Self-Healing H4 + real StreamSender (synthetic source, x264)
    add_executable(test_healing_sender
        ${TELSIZ_TESTS_DIR}/test_healing_sender.cpp
        ${TELSIZ_CLIENT_SRC}/video/StreamSender.cpp
        ${TELSIZ_CLIENT_SRC}/video/CaptureWin.cpp
        ${TELSIZ_CLIENT_SRC}/platform/Platform.cpp)
    target_include_directories(test_healing_sender PRIVATE ${TELSIZ_CLIENT_SRC} ${TELSIZ_TESTS_DIR}/../common)
    target_link_libraries(test_healing_sender PRIVATE Qt6::Gui Qt6::Core ${TELSIZ_FFMPEG_TARGET}
        d3d11 dxgi dwmapi winmm ws2_32 user32 gdi32 ole32 shell32 pdh psapi)
    set_target_properties(test_healing_sender PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    target_compile_options(test_healing_sender PRIVATE /utf-8 /Zc:__cplusplus)
    target_compile_definitions(test_healing_sender PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 TELSIZ_CAPTURE_SYNTHETIC)
    add_test(NAME test_healing_sender COMMAND test_healing_sender)
    set_tests_properties(test_healing_sender PROPERTIES TIMEOUT 120)
    set(TELSIZ_ALL_TESTS ${TELSIZ_ALL_TESTS} test_healing_sender)

    # Self-Healing H5 + real StreamSender -> StreamReceiver path (synthetic source, software decoder)
    telsiz_test(test_healing_video
        SOURCES ${TELSIZ_TESTS_DIR}/test_healing_video.cpp
                ${TELSIZ_CLIENT_SRC}/healing/RecoveryPolicy.cpp
                ${TELSIZ_CLIENT_SRC}/video/StreamSender.cpp
                ${TELSIZ_CLIENT_SRC}/video/StreamReceiver.cpp
                ${TELSIZ_CLIENT_SRC}/video/CaptureWin.cpp
                ${TELSIZ_CLIENT_SRC}/platform/Platform.cpp
        LIBS Qt6::Gui Qt6::Multimedia Qt6::Core ${TELSIZ_FFMPEG_TARGET}
        TIMEOUT 180)
    target_link_libraries(test_healing_video PRIVATE d3d11 dxgi dwmapi winmm ws2_32 user32 gdi32 ole32 shell32 pdh psapi)
    target_compile_definitions(test_healing_video PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 TELSIZ_CAPTURE_SYNTHETIC)

    # Resource management E1/E2: presentation pauses/transfer thins for an invisible stream, decoding continues (real path, hardware decoder)
    telsiz_test(test_resource_video
        SOURCES ${TELSIZ_TESTS_DIR}/test_resource_video.cpp
                ${TELSIZ_CLIENT_SRC}/healing/RecoveryPolicy.cpp
                ${TELSIZ_CLIENT_SRC}/video/StreamSender.cpp
                ${TELSIZ_CLIENT_SRC}/video/StreamReceiver.cpp
                ${TELSIZ_CLIENT_SRC}/video/CaptureWin.cpp
                ${TELSIZ_CLIENT_SRC}/platform/Platform.cpp
        LIBS Qt6::Gui Qt6::Multimedia Qt6::Core ${TELSIZ_FFMPEG_TARGET}
        TIMEOUT 180)
    target_link_libraries(test_resource_video PRIVATE d3d11 dxgi dwmapi winmm ws2_32 user32 gdi32 ole32 shell32 pdh psapi)
    target_compile_definitions(test_resource_video PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 TELSIZ_CAPTURE_SYNTHETIC)
endif()

# Iteration 18: update core (signature, policy, archive) — Python signs, product code verifies
add_executable(update_probe ${TELSIZ_TESTS_DIR}/update/update_probe.cpp)
set_target_properties(update_probe PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
sona_add_update_core(update_probe)
if(MSVC)
    target_compile_options(update_probe PRIVATE /utf-8 /Zc:__cplusplus)
endif()
if(Python3_Interpreter_FOUND)
    add_test(NAME test_update_core
             COMMAND ${Python3_EXECUTABLE} ${TELSIZ_TESTS_DIR}/update/update_core.py $<TARGET_FILE:update_probe>)
    set_tests_properties(test_update_core PROPERTIES TIMEOUT 120)
    set(TELSIZ_ALL_TESTS ${TELSIZ_ALL_TESTS} test_update_core)
endif()
if(WIN32 AND Python3_Interpreter_FOUND)
    # updater: install, interruption, rollback with a fake "Sona.exe" (only in a test key build; else SKIPPED)
    add_executable(update_fixture_app WIN32 ${TELSIZ_TESTS_DIR}/update/fixture_app.cpp)
    set_target_properties(update_fixture_app PROPERTIES CXX_STANDARD 20
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_test(NAME update_updater
             COMMAND ${Python3_EXECUTABLE} ${TELSIZ_TESTS_DIR}/update/update_e2e.py
                     --updater $<TARGET_FILE:SonaUpdater> --app $<TARGET_FILE:update_fixture_app>
                     --keys ${CMAKE_BINARY_DIR}/update-test-keys)
    set_tests_properties(update_updater PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
    add_test(NAME update_client
             COMMAND ${Python3_EXECUTABLE} ${TELSIZ_TESTS_DIR}/update/update_client.py
                     --exe $<TARGET_FILE:telsiz> --updater $<TARGET_FILE:SonaUpdater>
                     --keys ${CMAKE_BINARY_DIR}/update-test-keys)
    set_tests_properties(update_client PROPERTIES TIMEOUT 220)
    set(TELSIZ_ALL_TESTS ${TELSIZ_ALL_TESTS} update_updater update_client)
endif()

# QML interface regression: real application binary offscreen + synthetic server (needs Python 3)
if(WIN32)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        # Iteration 21: translation catalog check (missing/unfinished translation, placeholder, source leak)
        add_test(NAME i18n_catalog_check
                 COMMAND ${Python3_EXECUTABLE} ${TELSIZ_TESTS_DIR}/../tools/check_translations.py)
        set_tests_properties(i18n_catalog_check PROPERTIES TIMEOUT 60)
        set(TELSIZ_ALL_TESTS ${TELSIZ_ALL_TESTS} i18n_catalog_check)
        # Iteration 24.1: release gate and icon table
        add_test(NAME release_gate_logic COMMAND ${Python3_EXECUTABLE} ${TELSIZ_TESTS_DIR}/release_gate_test.py)
        set_tests_properties(release_gate_logic PROPERTIES TIMEOUT 60)
        set(TELSIZ_ALL_TESTS ${TELSIZ_ALL_TESTS} release_gate_logic)
        # Iteration 24.2: public repository sync guards
        add_test(NAME public_sync_logic COMMAND ${Python3_EXECUTABLE} ${TELSIZ_TESTS_DIR}/public_sync_test.py)
        set_tests_properties(public_sync_logic PROPERTIES TIMEOUT 120)
        set(TELSIZ_ALL_TESTS ${TELSIZ_ALL_TESTS} public_sync_logic)
        # Iteration 21: first start language, old profile migration, preference storage (offscreen, isolated profile)
        add_test(NAME i18n_language
                 COMMAND ${Python3_EXECUTABLE} ${TELSIZ_TESTS_DIR}/i18n_language.py --exe $<TARGET_FILE:telsiz>)
        set_tests_properties(i18n_language PROPERTIES TIMEOUT 400)
        set(TELSIZ_ALL_TESTS ${TELSIZ_ALL_TESTS} i18n_language)
        add_test(NAME ui_regression
                 COMMAND ${Python3_EXECUTABLE} ${TELSIZ_TESTS_DIR}/ui_regression.py --exe $<TARGET_FILE:telsiz>)
        set_tests_properties(ui_regression PROPERTIES TIMEOUT 200)
        set(TELSIZ_ALL_TESTS ${TELSIZ_ALL_TESTS} ui_regression)
        # 15.2.1: chat + embed geometry and scrolling (real delegates, seeded cache, network off)
        add_test(NAME chat_embed_regression
                 COMMAND ${Python3_EXECUTABLE} ${TELSIZ_TESTS_DIR}/chat_embed_regression.py --exe $<TARGET_FILE:telsiz>)
        set_tests_properties(chat_embed_regression PROPERTIES TIMEOUT 240)
        set(TELSIZ_ALL_TESTS ${TELSIZ_ALL_TESTS} chat_embed_regression)
        # 15.2.2: saved automatic sign-in at startup (valid/wrong password, closed/suspended server, TLS error, off)
        add_test(NAME startup_autologin
                 COMMAND ${Python3_EXECUTABLE} ${TELSIZ_TESTS_DIR}/startup_autologin.py --exe $<TARGET_FILE:telsiz>)
        set_tests_properties(startup_autologin PROPERTIES TIMEOUT 180)
        set(TELSIZ_ALL_TESTS ${TELSIZ_ALL_TESTS} startup_autologin)
        # Single instance + window activation (iteration 16.2): isolated profiles, offscreen, synthetic server
        add_test(NAME single_instance
                 COMMAND ${Python3_EXECUTABLE} ${TELSIZ_TESTS_DIR}/single_instance.py --exe $<TARGET_FILE:telsiz>)
        set_tests_properties(single_instance PROPERTIES TIMEOUT 240)
        set(TELSIZ_ALL_TESTS ${TELSIZ_ALL_TESTS} single_instance)
        # QML/C++ API surface: the moc metatypes dump must equal the baseline file (Q_PROPERTY/Q_INVOKABLE/signal)
        add_test(NAME qml_api_surface
                 COMMAND ${Python3_EXECUTABLE} ${TELSIZ_TESTS_DIR}/../scripts/qml-api-surface.py
                         --build-dir $<TARGET_PROPERTY:telsiz,BINARY_DIR> --baseline ${TELSIZ_TESTS_DIR}/qml_api_surface.txt)
        set_tests_properties(qml_api_surface PROPERTIES TIMEOUT 60)
        set(TELSIZ_ALL_TESTS ${TELSIZ_ALL_TESTS} qml_api_surface)
    endif()
endif()

# Iteration 24.1: embedded original notification sounds and removed old names (no audio device opened)
telsiz_test(test_sound_assets
    SOURCES ${TELSIZ_TESTS_DIR}/test_sound_assets.cpp
            ${TELSIZ_CLIENT_SRC}/audio/SoundLibrary.cpp ${TELSIZ_CLIENT_SRC}/audio/SoundSynth.cpp
            ${TELSIZ_CLIENT_SRC}/audio/miniaudio_impl.c
    LIBS Qt6::Core
    TIMEOUT 60)
target_include_directories(test_sound_assets PRIVATE ${miniaudio_SOURCE_DIR})
file(GLOB TELSIZ_TEST_SOUNDS CONFIGURE_DEPENDS "${TELSIZ_TESTS_DIR}/../sounds/*.wav")
qt_add_resources(test_sound_assets "sona_sounds_test" PREFIX "/sounds"
    BASE "${TELSIZ_TESTS_DIR}/../sounds" FILES ${TELSIZ_TEST_SOUNDS})

# Iteration 21.1: language matching, Unicode safety, font coverage and catalog loading
telsiz_test(test_i18n_unicode
    SOURCES ${TELSIZ_TESTS_DIR}/test_i18n_unicode.cpp
            ${TELSIZ_CLIENT_SRC}/app/LanguageManager.cpp ${TELSIZ_CLIENT_SRC}/app/Fonts.cpp
    LIBS Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick
    TIMEOUT 60)
set_tests_properties(test_i18n_unicode PROPERTIES WORKING_DIRECTORY $<TARGET_FILE_DIR:telsiz>)
add_custom_command(TARGET test_i18n_unicode POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${TELSIZ_TESTS_DIR}/../client/assets/fonts" "$<TARGET_FILE_DIR:test_i18n_unicode>/fonts")

# Iteration 21.2: new identity policy (server header; no Qt)
telsiz_test(test_identity_policy SOURCES ${TELSIZ_TESTS_DIR}/test_identity_policy.cpp)
target_include_directories(test_identity_policy PRIVATE ${TELSIZ_TESTS_DIR}/../server/src)

# On Windows the test processes must find Qt and vcpkg DLLs on PATH.
if(WIN32 AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
    get_target_property(_qt_core_loc Qt6::Core IMPORTED_LOCATION_RELEASE)
    if(NOT _qt_core_loc)
        get_target_property(_qt_core_loc Qt6::Core IMPORTED_LOCATION)
    endif()
    if(_qt_core_loc)
        get_filename_component(_qt_bin ${_qt_core_loc} DIRECTORY)
        foreach(t ${TELSIZ_ALL_TESTS})
            set_tests_properties(${t} PROPERTIES
                ENVIRONMENT_MODIFICATION "TELSIZ_NO_CAPTURE=set:1;PATH=path_list_prepend:${_qt_bin}")
        endforeach()
        if(TELSIZ_ASAN_BIN)
            set_tests_properties(test_receiver_lifetime_asan test_activity_host_asan PROPERTIES
                ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qt_bin};PATH=path_list_prepend:${TELSIZ_ASAN_BIN}")
        endif()
    endif()
endif()

# =============================================================================
#  Sona desktop client
#  Dependencies: Qt 6.4+ (Quick, QuickControls2, Multimedia, Network),
#                 FFmpeg (avcodec, avutil, swscale), Opus
#  Downloaded automatically: miniaudio (audio I/O), RNNoise (noise suppression)
# =============================================================================

# 6.7: the activity view is a separate window, embedded with WindowContainer
find_package(Qt6 6.7 REQUIRED COMPONENTS Core Gui Widgets Svg Quick QuickControls2 Multimedia Network LinguistTools)
qt_standard_project_setup()

include(FetchContent)
set(FETCHCONTENT_QUIET ON)

# Version header (single source: root CMakeLists.txt)
if(NOT SONA_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)([-+].*)?$")
    message(FATAL_ERROR "SONA_VERSION must be SemVer: ${SONA_VERSION}")
endif()
set(SONA_VERSION_MAJOR ${CMAKE_MATCH_1})
set(SONA_VERSION_MINOR ${CMAKE_MATCH_2})
set(SONA_VERSION_PATCH ${CMAKE_MATCH_3})
set(SONA_GEN_DIR ${CMAKE_BINARY_DIR}/generated)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/../cmake/Version.h.in ${SONA_GEN_DIR}/SonaVersion.h @ONLY)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/assets/sona.rc.in ${SONA_GEN_DIR}/sona.rc @ONLY)

# ------------------------------------------------------------------ miniaudio
FetchContent_Declare(miniaudio
    GIT_REPOSITORY https://github.com/mackron/miniaudio.git
    GIT_TAG        0.11.21
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  _none_)          # Do not add the CMake project; only the header is needed
FetchContent_MakeAvailable(miniaudio)
# Tags can move; verify the expected commit (0.11.21 = 4a5b74be…). Skipped without git.
set(TELSIZ_MINIAUDIO_COMMIT 4a5b74bef029b3592c54b6048650ee5f972c1a48)
find_package(Git QUIET)
if(GIT_FOUND AND EXISTS "${miniaudio_SOURCE_DIR}/.git")
    execute_process(COMMAND ${GIT_EXECUTABLE} -C "${miniaudio_SOURCE_DIR}" rev-parse HEAD
        OUTPUT_VARIABLE _ma_head OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(NOT _ma_head STREQUAL TELSIZ_MINIAUDIO_COMMIT)
        message(FATAL_ERROR "miniaudio commit differs from expected: ${_ma_head} (expected ${TELSIZ_MINIAUDIO_COMMIT}). The tag may have moved; update THIRD_PARTY_NOTICES.md and the SBOM.")
    endif()
endif()

# -------------------------------------------------------------------- RNNoise
option(TELSIZ_RNNOISE "RNNoise AI noise suppression" ON)
set(TELSIZ_RNNOISE_LEGACY_DIR "" CACHE PATH "EXPERIMENTAL: local RNNoise 0.1.1 source (empty: 0.2 is downloaded)")
if(TELSIZ_RNNOISE AND TELSIZ_RNNOISE_LEGACY_DIR)
    include(${CMAKE_SOURCE_DIR}/experimental/rnnoise-legacy.cmake)
    sona_add_rnnoise_legacy(${TELSIZ_RNNOISE_LEGACY_DIR})
elseif(TELSIZ_RNNOISE)
    FetchContent_Declare(rnnoise
        URL https://github.com/xiph/rnnoise/releases/download/v0.2/rnnoise-0.2.tar.gz
        URL_HASH SHA256=90fce4b00b9ff24c08dbfe31b82ffd43bae383d85c5535676d28b0a2b11c0d37
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR _none_)
    FetchContent_MakeAvailable(rnnoise)
    set(RN ${rnnoise_SOURCE_DIR}/src)
    add_library(rnnoise STATIC
        ${RN}/denoise.c ${RN}/rnn.c ${RN}/pitch.c ${RN}/kiss_fft.c ${RN}/celt_lpc.c
        ${RN}/nnet.c ${RN}/nnet_default.c ${RN}/parse_lpcnet_weights.c
        ${RN}/rnnoise_data.c ${RN}/rnnoise_tables.c)
    # 16.3: RNNoise's own x86 SIMD paths (SSE4.1 / AVX2+FMA), chosen by a run time CPU + operating system check.
    # Global compile flags unchanged: only two files are built with their own instruction set; SSE2 path on unsupported CPUs.
    # rnn_x86_select.c (XGETBV check added) is used instead of the upstream x86cpu.c.
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64|amd64" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
        target_sources(rnnoise PRIVATE ${RN}/x86/x86_dnn_map.c ${RN}/x86/nnet_sse4_1.c ${RN}/x86/nnet_avx2.c
                       ${CMAKE_CURRENT_SOURCE_DIR}/third_party/rnnoise_compat/rnn_x86_select.c)
        target_compile_definitions(rnnoise PRIVATE RNN_ENABLE_X86_RTCD)
        target_compile_definitions(rnnoise INTERFACE TELSIZ_RNNOISE_X86_RTCD)   # test_audio_engine rnnsimd
        if(MSVC)
            set_source_files_properties(${RN}/x86/nnet_sse4_1.c PROPERTIES COMPILE_DEFINITIONS OPUS_X86_MAY_HAVE_SSE4_1)
            set_source_files_properties(${RN}/x86/nnet_avx2.c PROPERTIES COMPILE_OPTIONS /arch:AVX2)
        else()
            set_source_files_properties(${RN}/x86/nnet_sse4_1.c PROPERTIES COMPILE_OPTIONS -msse4.1)
            set_source_files_properties(${RN}/x86/nnet_avx2.c PROPERTIES COMPILE_OPTIONS "-mavx2;-mfma")
        endif()
    endif()
    target_include_directories(rnnoise PUBLIC ${rnnoise_SOURCE_DIR}/include
                               PRIVATE ${RN} ${CMAKE_CURRENT_SOURCE_DIR}/third_party/rnnoise_compat)
    if(MSVC)
        target_compile_options(rnnoise PRIVATE /wd4244 /wd4305 /wd4267 /wd4068 /fp:fast)
        target_compile_definitions(rnnoise PRIVATE _USE_MATH_DEFINES)
        # MSVC x64 does not define __SSE2__; x64 always has SSE2 -> enable the SIMD path
        if(CMAKE_SIZEOF_VOID_P EQUAL 8)
            target_compile_definitions(rnnoise PRIVATE OPUS_X86_MAY_HAVE_SSE OPUS_X86_MAY_HAVE_SSE2)
        endif()
    else()
        target_compile_options(rnnoise PRIVATE -O3 -w)
        target_link_libraries(rnnoise PRIVATE m)
    endif()
    set_target_properties(rnnoise PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

# --------------------------------------------------------------------- FFmpeg
find_package(PkgConfig QUIET)
set(TELSIZ_FFMPEG_TARGET "")
if(PKG_CONFIG_FOUND)
    pkg_check_modules(FFMPEG IMPORTED_TARGET libavcodec libavutil libswscale)
    if(FFMPEG_FOUND)
        set(TELSIZ_FFMPEG_TARGET PkgConfig::FFMPEG)
    endif()
endif()
if(NOT TELSIZ_FFMPEG_TARGET)
    # vcpkg / manual install (e.g. FFMPEG_ROOT=C:/ffmpeg)
    find_path(AVCODEC_INCLUDE_DIR libavcodec/avcodec.h HINTS ${FFMPEG_ROOT}/include)
    find_library(AVCODEC_LIBRARY avcodec HINTS ${FFMPEG_ROOT}/lib)
    find_library(AVUTIL_LIBRARY avutil HINTS ${FFMPEG_ROOT}/lib)
    find_library(SWSCALE_LIBRARY swscale HINTS ${FFMPEG_ROOT}/lib)
    if(NOT AVCODEC_INCLUDE_DIR OR NOT AVCODEC_LIBRARY OR NOT AVUTIL_LIBRARY OR NOT SWSCALE_LIBRARY)
        message(FATAL_ERROR "FFmpeg not found. Install 'ffmpeg[avcodec,swscale,nvcodec,amf,qsv,x264]' with vcpkg or pass -DFFMPEG_ROOT=...")
    endif()
    add_library(telsiz_ffmpeg INTERFACE)
    target_include_directories(telsiz_ffmpeg INTERFACE ${AVCODEC_INCLUDE_DIR})
    target_link_libraries(telsiz_ffmpeg INTERFACE ${AVCODEC_LIBRARY} ${SWSCALE_LIBRARY} ${AVUTIL_LIBRARY})
    set(TELSIZ_FFMPEG_TARGET telsiz_ffmpeg)
endif()

# ----------------------------------------------------------------------- Opus
find_package(Opus CONFIG QUIET)
if(TARGET Opus::opus)
    set(TELSIZ_OPUS_TARGET Opus::opus)
else()
    pkg_check_modules(OPUS REQUIRED IMPORTED_TARGET opus)
    set(TELSIZ_OPUS_TARGET PkgConfig::OPUS)
endif()

# ------------------------------------------------------------------- SpeexDSP
# Echo cancellation (AEC). If not found the application is built without it.
set(TELSIZ_SPEEX_TARGET "")
if(PKG_CONFIG_FOUND)
    pkg_check_modules(SPEEXDSP IMPORTED_TARGET speexdsp)
    if(SPEEXDSP_FOUND)
        set(TELSIZ_SPEEX_TARGET PkgConfig::SPEEXDSP)
    endif()
endif()
if(NOT TELSIZ_SPEEX_TARGET)
    find_path(SPEEXDSP_INCLUDE_DIR speex/speex_echo.h)
    find_library(SPEEXDSP_LIBRARY NAMES speexdsp libspeexdsp)
    if(SPEEXDSP_INCLUDE_DIR AND SPEEXDSP_LIBRARY)
        add_library(telsiz_speexdsp INTERFACE)
        target_include_directories(telsiz_speexdsp INTERFACE ${SPEEXDSP_INCLUDE_DIR})
        target_link_libraries(telsiz_speexdsp INTERFACE ${SPEEXDSP_LIBRARY})
        set(TELSIZ_SPEEX_TARGET telsiz_speexdsp)
    endif()
endif()
if(TELSIZ_SPEEX_TARGET)
    message(STATUS "Echo cancellation (SpeexDSP AEC): ON")
else()
    message(WARNING "SpeexDSP not found: echo cancellation disabled")
endif()

# ---------------------------------------------------------------------- X11
if(UNIX AND NOT APPLE)
    find_package(X11 REQUIRED COMPONENTS Xext Xfixes Xrandr)
endif()

# --------------------------------------------------------------- application
# Performance Monitor system measurement: Windows (Win32/PDH/DXGI) or /proc
if(WIN32)
    set(TELSIZ_SYSSTATS_SRC src/perf/SystemStats_win.cpp)
else()
    set(TELSIZ_SYSSTATS_SRC src/perf/SystemStats_linux.cpp)
endif()
if(WIN32)   # UDP media protection: Windows CNG, OpenSSL elsewhere
    set(TELSIZ_CRYPTO_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../common/crypto/AeadCng.cpp)
    set(TELSIZ_CRYPTO_LIB bcrypt)
else()
    find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto)
    set(TELSIZ_CRYPTO_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../common/crypto/AeadOpenSsl.cpp)
    set(TELSIZ_CRYPTO_LIB OpenSSL::Crypto)
endif()
qt_add_executable(telsiz WIN32 MACOSX_BUNDLE
    src/main.cpp
    src/platform/Platform.cpp src/platform/Platform.h
    src/platform/AppIdentity.cpp src/platform/AppIdentity.h
    src/platform/ShareHighlight.cpp src/platform/ShareHighlight.h
    src/app/SingleInstance.cpp src/app/SingleInstance.h
    src/app/ConnectionFile.cpp src/app/ConnectionFile.h
    src/update/UpdateManager.cpp src/update/UpdateManager.h src/update/ReleaseProvider.h
    src/update/GitHubReleaseProvider.cpp src/update/GitHubReleaseProvider.h
    src/update/UpdateStartup.cpp src/update/UpdateStartup.h
    src/app/UiMetrics.cpp src/app/UiMetrics.h
    src/app/LanguageManager.cpp src/app/LanguageManager.h
    src/app/Fonts.cpp src/app/Fonts.h src/app/TextUtil.h
    src/perf/PerfMonitor.cpp src/perf/PerfMonitor.h src/perf/PerfCollector.cpp src/perf/PerfCollector.h src/adaptive/AdaptivePolicy.cpp src/adaptive/AdaptivePolicy.h
    src/healing/RecoveryPolicy.cpp src/healing/RecoveryPolicy.h
    src/resource/ResourcePolicy.cpp src/resource/ResourcePolicy.h
    src/runtime/RuntimeCoordinator.cpp src/runtime/RuntimeCoordinator.h
    src/perf/PerfHealth.cpp src/perf/PerfHealth.h src/perf/PerfSnapshot.h src/perf/SystemStats.h
    ${TELSIZ_SYSSTATS_SRC}
    src/app/ChatFormat.cpp src/app/ChatFormat.h
    src/app/CodeTools.cpp src/app/CodeTools.h
    src/app/linkpreview/SafeFetcher.cpp src/app/linkpreview/SafeFetcher.h src/app/linkpreview/PreviewService.cpp src/app/linkpreview/PreviewService.h src/app/linkpreview/LinkImageProvider.h
    src/app/linkpreview/UrlPolicy.h src/app/linkpreview/AddressPolicy.h src/app/linkpreview/HtmlMeta.h src/app/linkpreview/Adapters.h
    src/net/MediaTransport.cpp src/net/MediaTransport.h
    src/net/ControlClient.cpp src/net/ControlClient.h
    src/app/AdminController.cpp src/app/AdminController.h
    src/net/SecureSocket.cpp src/net/SecureSocket.h
    ${TELSIZ_CRYPTO_SRC}
    src/net/FileTransferManager.cpp src/net/FileTransferManager.h
    src/audio/AudioEngine.cpp src/audio/AudioEngine.h src/audio/SoundSynth.cpp src/audio/SoundSynth.h
    src/audio/JitterBuffer.cpp src/audio/JitterBuffer.h
    src/audio/NoiseSuppressor.cpp src/audio/NoiseSuppressor.h
    src/audio/VoiceFilters.cpp src/audio/VoiceFilters.h
    src/audio/SoundLibrary.cpp src/audio/SoundLibrary.h
    src/audio/RingBuffer.h src/audio/AudioMetrics.h src/audio/ClockDrift.h
    src/audio/miniaudio_impl.c
    src/video/ScreenCapture.h
    src/video/CaptureWin.cpp
    src/video/CaptureX11.cpp
    src/video/StreamSender.cpp src/video/StreamSender.h src/video/Packetizer.h
    src/video/StreamReceiver.cpp src/video/StreamReceiver.h
    src/app/AppController.cpp src/app/AppController.h
    src/app/ProfileImageDecode.h
    src/app/Models.cpp src/app/Models.h
    src/app/Settings.cpp src/app/Settings.h
    src/app/SecureStore.cpp src/app/SecureStore.h
    src/app/ImageProviders.cpp src/app/ImageProviders.h
    src/app/TrayController.cpp src/app/TrayController.h
    src/app/ActivityManager.cpp src/app/ActivityManager.h
    src/app/ActivityFiles.cpp src/app/ActivityFiles.h
    src/app/ActivityPackage.cpp src/app/ActivityPackage.h
    src/app/ActivityHost.cpp src/app/ActivityHost.h
    src/platform/WindowFrame.cpp src/platform/WindowFrame.h
)

set(TELSIZ_QML_FILES
    qml/Main.qml
    qml/AdminPanel.qml
    qml/AdminTable.qml
    qml/AdminPrompt.qml
    qml/AdminLoginDialog.qml
    qml/AdminOverviewPage.qml
    qml/AdminPerformancePage.qml
    qml/AdminUsersPage.qml
    qml/AdminRoomsPage.qml
    qml/AdminRolesPage.qml
    qml/AdminBansPage.qml
    qml/AdminMessagesPage.qml
    qml/AdminFilesPage.qml
    qml/AdminActivitiesPage.qml
    qml/AdminSettingsPage.qml
    qml/AdminAuditPage.qml
    qml/Theme.qml
    qml/ConfirmDialog.qml
    qml/ProfileCard.qml
    qml/MentionPopup.qml
    qml/DevicePopover.qml
    qml/ChatSearch.qml
    qml/Icon.qml
    qml/IconButton.qml
    qml/Avatar.qml
    qml/TextInputField.qml
    qml/PrimaryButton.qml
    qml/ToggleSwitch.qml
    qml/SliderRow.qml
    qml/ComboRow.qml
    qml/LanguagePicker.qml
    qml/ConnectView.qml
    qml/NameDialog.qml
    qml/MainView.qml
    qml/ChannelSidebar.qml
    qml/UserRow.qml
    qml/UserPanel.qml
    qml/ChatView.qml
    qml/MessageBody.qml
    qml/CodeBlock.qml
    qml/StreamStage.qml
    qml/StreamTile.qml
    qml/StreamSetupDialog.qml
    qml/SettingsDialog.qml
    qml/UpdateDialog.qml
    qml/UpdatePanel.qml
    qml/Toast.qml
    qml/RoomIcon.qml
    qml/RoomEditDialog.qml
    qml/SoundPicker.qml
    qml/ReadReceipts.qml
    qml/ActivityPanel.qml
    qml/ActivityTile.qml
    qml/ActivityRoot.qml
    qml/TitleBar.qml
    qml/Banner.qml
    qml/MemberCards.qml
    qml/EmojiPicker.qml
    qml/FileCard.qml
    qml/LinkPreviewCard.qml
    qml/TransferList.qml
    qml/ImageViewer.qml
    qml/PerformanceDialog.qml
    qml/Sparkline.qml
    qml/FadeEdges.qml
    qml/ThinScrollBar.qml
    qml/AppMenu.qml
    qml/AppMenuItem.qml
    qml/AttachmentTray.qml
    qml/FileIcon.qml
    qml/QuickSwitcher.qml
)
# QML files are placed at the module root (beside qmldir): singletons and types resolve without trouble
foreach(f ${TELSIZ_QML_FILES})
    get_filename_component(n ${f} NAME)
    set_source_files_properties(${f} PROPERTIES QT_RESOURCE_ALIAS ${n})
endforeach()
set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_qml_module(telsiz
    URI Telsiz
    VERSION 1.0
    RESOURCE_PREFIX /qt/qml
    QML_FILES ${TELSIZ_QML_FILES}
    RESOURCES
        assets/sona.png
)

# Translations: source language Turkish; .qm files are embedded (:/i18n/sona_<lang>.qm). Only the active language is loaded.
# sona_tr.ts is only for plural (%n) forms. Update: scripts/i18n-update.ps1
set(TELSIZ_LANGUAGES en de fr es it pt_BR pt_PT nl ru uk pl cs ro sv el zh_CN zh_TW ja ko hi bn ur ar fa he id vi th az)
set(TELSIZ_TS_FILES "")
foreach(lang ${TELSIZ_LANGUAGES})
    list(APPEND TELSIZ_TS_FILES i18n/sona_${lang}.ts)
endforeach()
# Built-in activities run in a separate QML engine but use the application's translators
qt_add_translations(telsiz
    TS_FILES ${TELSIZ_TS_FILES}
    PLURALS_TS_FILE i18n/sona_tr.ts
    SOURCE_TARGETS telsiz
    SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/../server/activities/cizim/main.qml
            ${CMAKE_CURRENT_SOURCE_DIR}/../server/optional/presentation/sunum/main.qml
    RESOURCE_PREFIX /i18n
    LUPDATE_OPTIONS -no-obsolete -locations none -source-language tr_TR)

# Qt's own texts (dialog buttons etc.): only the languages Qt provides (:/qtbase/)
find_path(TELSIZ_QT_QM_DIR qtbase_tr.qm
    HINTS "${QT6_INSTALL_PREFIX}/translations" "${Qt6_DIR}/../../../translations" /usr/share/qt6/translations)
if(TELSIZ_QT_QM_DIR)
    set(TELSIZ_QT_QM "")
    foreach(lang ${TELSIZ_LANGUAGES} tr)
        if(EXISTS "${TELSIZ_QT_QM_DIR}/qtbase_${lang}.qm")
            list(APPEND TELSIZ_QT_QM "${TELSIZ_QT_QM_DIR}/qtbase_${lang}.qm")
        endif()
    endforeach()
    qt_add_resources(telsiz "qtbase_qm" PREFIX /qtbase BASE "${TELSIZ_QT_QM_DIR}" FILES ${TELSIZ_QT_QM})
endif()

# Small Noto fallback font set (SIL OFL): fonts/ beside the exe (loaded only when needed)
add_custom_command(TARGET telsiz POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts" "$<TARGET_FILE_DIR:telsiz>/fonts")

target_include_directories(telsiz PRIVATE src ${SONA_GEN_DIR} ${miniaudio_SOURCE_DIR})
target_link_libraries(telsiz PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Svg Qt6::Quick Qt6::QuickControls2 Qt6::Multimedia Qt6::Network
    telsiz_common ${TELSIZ_FFMPEG_TARGET} ${TELSIZ_OPUS_TARGET} ${TELSIZ_CRYPTO_LIB})

sona_add_update_core(telsiz)   # update verification (manifest, signature, safe archive)

target_compile_definitions(telsiz PRIVATE
    MA_NO_ENCODING MA_NO_GENERATION MA_NO_RESOURCE_MANAGER MA_NO_NODE_GRAPH MA_NO_ENGINE)   # decoder on: notification sounds (WAV/MP3/FLAC)

# Notification sounds: all audio files in the sounds/ folder of the project root are embedded (:/sounds/<name>).
# Adding a file to the folder and rebuilding is enough (CONFIGURE_DEPENDS picks up new files).
set(TELSIZ_SOUNDS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../sounds")
file(GLOB TELSIZ_SOUND_FILES CONFIGURE_DEPENDS
    "${TELSIZ_SOUNDS_DIR}/*.wav" "${TELSIZ_SOUNDS_DIR}/*.WAV" "${TELSIZ_SOUNDS_DIR}/*.mp3" "${TELSIZ_SOUNDS_DIR}/*.MP3"
    "${TELSIZ_SOUNDS_DIR}/*.flac" "${TELSIZ_SOUNDS_DIR}/*.FLAC")
list(REMOVE_DUPLICATES TELSIZ_SOUND_FILES)
# .qrc is an XML file: files with & < > " in the name break the build; skip and warn
set(_ok_sounds "")
foreach(_f ${TELSIZ_SOUND_FILES})
    get_filename_component(_n "${_f}" NAME)
    if(_n MATCHES "[&<>\"]")
        message(WARNING "Notification sound skipped (the name must not contain & < > \"): ${_n}")
    else()
        list(APPEND _ok_sounds "${_f}")
    endif()
endforeach()
set(TELSIZ_SOUND_FILES ${_ok_sounds})
list(LENGTH TELSIZ_SOUND_FILES TELSIZ_SOUND_COUNT)
message(STATUS "Bildirim sesleri: ${TELSIZ_SOUND_COUNT} dosya (${TELSIZ_SOUNDS_DIR})")
if(TELSIZ_SOUND_COUNT GREATER 0)
    qt_add_resources(telsiz "sona_sounds"
        PREFIX "/sounds"
        BASE "${TELSIZ_SOUNDS_DIR}"
        BIG_RESOURCES
        FILES ${TELSIZ_SOUND_FILES})
endif()

if(TELSIZ_SPEEX_TARGET)
    target_link_libraries(telsiz PRIVATE ${TELSIZ_SPEEX_TARGET})
    target_compile_definitions(telsiz PRIVATE TELSIZ_HAVE_SPEEXDSP)
endif()

if(TELSIZ_RNNOISE)
    target_link_libraries(telsiz PRIVATE rnnoise)
    target_compile_definitions(telsiz PRIVATE TELSIZ_HAVE_RNNOISE)
endif()

# HC-4: TELSIZ_FAULT fault injection only in a test build (application level scenarios). Production package: OFF.
option(TELSIZ_FAULT_INJECTION "Test: synthetic fault injection with the TELSIZ_FAULT environment variable" OFF)
if(TELSIZ_FAULT_INJECTION)
    target_compile_definitions(telsiz PRIVATE TELSIZ_FAULT_INJECTION)
endif()

if(WIN32)
    target_sources(telsiz PRIVATE ${SONA_GEN_DIR}/sona.rc)   # .exe icon + version resource
    target_compile_definitions(telsiz PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
    target_link_libraries(telsiz PRIVATE d3d11 dxgi dwmapi winmm ws2_32 crypt32 user32 gdi32 ole32 shell32 qwave propsys shlwapi uuid)
    if(MSVC)
        target_compile_options(telsiz PRIVATE /utf-8 /W3 /permissive- /Zc:__cplusplus)
    endif()
elseif(APPLE)
    target_link_libraries(telsiz PRIVATE "-framework CoreAudio" "-framework AudioToolbox" "-framework CoreFoundation")
else()
    target_compile_definitions(telsiz PRIVATE TELSIZ_HAVE_X11)
    target_link_libraries(telsiz PRIVATE X11::X11 X11::Xext X11::Xfixes X11::Xrandr pthread dl m)
endif()

if(NOT MSVC)
    target_compile_options(telsiz PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# So it does not clash with the "Telsiz" QML module directory in the build folder on Linux/macOS
if(WIN32)
    set_target_properties(telsiz PROPERTIES OUTPUT_NAME "Sona")
else()
    set_target_properties(telsiz PROPERTIES OUTPUT_NAME "sona-desktop")
endif()

install(TARGETS telsiz BUNDLE DESTINATION . RUNTIME DESTINATION bin)

if(TELSIZ_BUILD_TESTS)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../tests ${CMAKE_CURRENT_BINARY_DIR}/tests)
endif()
# 16.3 TELSIZ_LTO (off by default): product + measurement tools (tests and ASan targets excluded)
if(COMMAND telsiz_enable_lto)
    telsiz_enable_lto(telsiz rnnoise telsiz_audio_core bench_audio bench_video)
endif()
# 16.3: separate symbol file (Sona.pdb) — kept for crash stack traces, NOT packaged (build-windows.ps1 copies only the exe).
# /Zi does not change code generation; since /DEBUG defaults to /OPT:NOREF, REF/ICF are kept explicitly (same exe code).
option(TELSIZ_PDB "MSVC Release: produce Sona.pdb (exe code unchanged)" ON)
if(MSVC AND TELSIZ_PDB)
    target_compile_options(telsiz PRIVATE $<$<CONFIG:Release>:/Zi>)
    target_link_options(telsiz PRIVATE "$<$<CONFIG:Release>:/DEBUG;/OPT:REF;/OPT:ICF>")
endif()

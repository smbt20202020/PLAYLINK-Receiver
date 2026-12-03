cmake_minimum_required(VERSION 3.21)

project(PlaylinkReceiver VERSION 0.5.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(ENABLE_SRT "Enable real libsrt transport support" OFF)
option(ENABLE_FFMPEG "Enable real FFmpeg video decoding support" OFF)
option(ENABLE_DECKLINK "Enable Blackmagic DeckLink output module" OFF)
option(ENABLE_NDI "Enable NDI output module" OFF)

set(PLAYLINK_SRT_ROOT "" CACHE PATH "Optional root path for libsrt")
set(PLAYLINK_FFMPEG_ROOT "" CACHE PATH "Optional root path for FFmpeg")
set(PLAYLINK_NDI_ROOT "" CACHE PATH "Optional root path for NDI SDK")
set(PLAYLINK_DECKLINK_ROOT "" CACHE PATH "Optional root path for Blackmagic DeckLink SDK")

set(CORE_SOURCES
    src/core/ChannelProfile.hpp
    src/core/ChannelProfile.cpp
    src/core/AccessControl.hpp
    src/core/AccessControl.cpp
    src/core/SecretVault.hpp
    src/core/SecretVault.cpp
    src/core/ChannelManager.hpp
    src/core/ChannelManager.cpp
)

set(INGEST_SOURCES
    src/ingest/SrtIngestTypes.hpp
    src/ingest/SrtConfigValidation.hpp
    src/ingest/SrtIngestEngine.hpp
    src/ingest/SrtIngestEngine.cpp
    src/ingest/MpegTsDemuxer.hpp
    src/ingest/MpegTsDemuxer.cpp
)

set(DECODE_SOURCES
    src/decode/FrameDecoder.hpp
    src/decode/FrameDecoder.cpp
    src/decode/AudioDecoder.hpp
    src/decode/AudioDecoder.cpp
)

set(PIPELINE_SOURCES
    src/pipeline/VideoIngestPipeline.hpp
    src/pipeline/VideoIngestPipeline.cpp
)

set(OUTPUT_SOURCES
    src/output/OutputDevice.hpp
    src/output/OutputDevices.hpp
    src/output/OutputDevices.cpp
    src/output/WasapiAudioOutput.hpp
    src/output/WasapiAudioOutput.cpp
)

if(WIN32)
    # The user-facing Windows application uses the native Win32 shell.
    add_executable(PlaylinkReceiver WIN32
        src/app/WindowsMain.cpp
        src/app/ReceiverWorker.hpp
        src/app/ReceiverWorker.cpp
        ${CORE_SOURCES}
        ${INGEST_SOURCES}
        ${DECODE_SOURCES}
        ${PIPELINE_SOURCES}
        ${OUTPUT_SOURCES}
    )
else()
    # Keep a portable diagnostics entry point for non-Windows development.
    add_executable(PlaylinkReceiver
        src/main.cpp
        ${CORE_SOURCES}
        ${INGEST_SOURCES}
        ${DECODE_SOURCES}
        ${PIPELINE_SOURCES}
        ${OUTPUT_SOURCES}
    )
endif()

# CI runs this console target; it must not launch and wait for the GUI event loop.
add_executable(PlaylinkReceiverDiagnostics src/main.cpp)

# Deterministic unit tests for transport-independent reconnect policy.
enable_testing()
add_executable(PlaylinkReconnectBackoffTests tests/ReconnectBackoffTests.cpp)
target_include_directories(PlaylinkReconnectBackoffTests PRIVATE src)
add_test(NAME PlaylinkReconnectBackoffTests COMMAND PlaylinkReconnectBackoffTests)

add_executable(PlaylinkSrtConfigValidationTests tests/SrtConfigValidationTests.cpp)
target_include_directories(PlaylinkSrtConfigValidationTests PRIVATE src)
add_test(NAME PlaylinkSrtConfigValidationTests COMMAND PlaylinkSrtConfigValidationTests)

add_executable(PlaylinkVideoFrameValidationTests tests/VideoFrameValidationTests.cpp)
target_include_directories(PlaylinkVideoFrameValidationTests PRIVATE src)
add_test(NAME PlaylinkVideoFrameValidationTests COMMAND PlaylinkVideoFrameValidationTests)

add_executable(PlaylinkAudioPlaybackQueueTests tests/AudioPlaybackQueueTests.cpp)
target_include_directories(PlaylinkAudioPlaybackQueueTests PRIVATE src)
add_test(NAME PlaylinkAudioPlaybackQueueTests COMMAND PlaylinkAudioPlaybackQueueTests)

add_executable(PlaylinkAudioDecoderConfigTests
    tests/AudioDecoderConfigTests.cpp
    src/decode/AudioDecoder.cpp)
target_include_directories(PlaylinkAudioDecoderConfigTests PRIVATE src)
add_test(NAME PlaylinkAudioDecoderConfigTests COMMAND PlaylinkAudioDecoderConfigTests)
add_executable(PlaylinkDecodedTimestampTests tests/DecodedTimestampTests.cpp)
target_include_directories(PlaylinkDecodedTimestampTests PRIVATE src)
add_test(NAME PlaylinkDecodedTimestampTests COMMAND PlaylinkDecodedTimestampTests)
add_executable(PlaylinkAudioSampleBufferTests tests/AudioSampleBufferTests.cpp)
target_include_directories(PlaylinkAudioSampleBufferTests PRIVATE src)
add_test(NAME PlaylinkAudioSampleBufferTests COMMAND PlaylinkAudioSampleBufferTests)

add_executable(PlaylinkAudioClockPresentationTests tests/AudioClockPresentationTests.cpp)
target_include_directories(PlaylinkAudioClockPresentationTests PRIVATE src)
add_test(NAME PlaylinkAudioClockPresentationTests COMMAND PlaylinkAudioClockPresentationTests)

add_executable(PlaylinkMediaTimelineTests tests/MediaTimelineTests.cpp)
target_include_directories(PlaylinkMediaTimelineTests PRIVATE src)
add_test(NAME PlaylinkMediaTimelineTests COMMAND PlaylinkMediaTimelineTests)

add_executable(PlaylinkMediaSchedulePlannerTests tests/MediaSchedulePlannerTests.cpp)
target_include_directories(PlaylinkMediaSchedulePlannerTests PRIVATE src)
add_test(NAME PlaylinkMediaSchedulePlannerTests COMMAND PlaylinkMediaSchedulePlannerTests)

add_executable(PlaylinkMediaPresentationSchedulerTests tests/MediaPresentationSchedulerTests.cpp)
target_include_directories(PlaylinkMediaPresentationSchedulerTests PRIVATE src)
add_test(NAME PlaylinkMediaPresentationSchedulerTests COMMAND PlaylinkMediaPresentationSchedulerTests)

add_executable(PlaylinkDecodedMediaQueueTests tests/DecodedMediaQueueTests.cpp)
target_include_directories(PlaylinkDecodedMediaQueueTests PRIVATE src)
add_test(NAME PlaylinkDecodedMediaQueueTests COMMAND PlaylinkDecodedMediaQueueTests)

add_executable(PlaylinkMediaStartupPolicyTests tests/MediaStartupPolicyTests.cpp)
target_include_directories(PlaylinkMediaStartupPolicyTests PRIVATE src)
add_test(NAME PlaylinkMediaStartupPolicyTests COMMAND PlaylinkMediaStartupPolicyTests)

add_executable(PlaylinkResampledAudioTimestampTests tests/ResampledAudioTimestampTests.cpp)
target_include_directories(PlaylinkResampledAudioTimestampTests PRIVATE src)
add_test(NAME PlaylinkResampledAudioTimestampTests COMMAND PlaylinkResampledAudioTimestampTests)

add_executable(PlaylinkAudioResampleCapacityTests tests/AudioResampleCapacityTests.cpp)
target_include_directories(PlaylinkAudioResampleCapacityTests PRIVATE src)
add_test(NAME PlaylinkAudioResampleCapacityTests COMMAND PlaylinkAudioResampleCapacityTests)

add_executable(PlaylinkPresentationWaitTests tests/PresentationWaitTests.cpp)
target_include_directories(PlaylinkPresentationWaitTests PRIVATE src)
add_test(NAME PlaylinkPresentationWaitTests COMMAND PlaylinkPresentationWaitTests)
target_include_directories(PlaylinkReceiver PRIVATE src)
target_include_directories(PlaylinkReceiverDiagnostics PRIVATE src)

set(PLAYLINK_ACTIVE_SRT OFF)
set(PLAYLINK_ACTIVE_FFMPEG OFF)
set(PLAYLINK_ACTIVE_NDI OFF)
set(PLAYLINK_ACTIVE_DECKLINK OFF)

if(ENABLE_SRT)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        # Use an imported target so pkg-config's library directories and any
        # required compile/link flags are propagated on Windows as well.
        pkg_check_modules(SRT QUIET IMPORTED_TARGET srt)
    endif()
    if(SRT_FOUND)
        set(PLAYLINK_ACTIVE_SRT ON)
        target_compile_definitions(PlaylinkReceiver PRIVATE PLAYLINK_HAS_SRT)
        target_link_libraries(PlaylinkReceiver PRIVATE PkgConfig::SRT)
    else()
        find_path(SRT_INCLUDE_DIR srt/srt.h HINTS "${PLAYLINK_SRT_ROOT}/include")
        find_library(SRT_LIBRARY NAMES srt srt_static HINTS "${PLAYLINK_SRT_ROOT}/lib")
        if(SRT_INCLUDE_DIR AND SRT_LIBRARY)
            set(PLAYLINK_ACTIVE_SRT ON)
            target_compile_definitions(PlaylinkReceiver PRIVATE PLAYLINK_HAS_SRT)
            target_include_directories(PlaylinkReceiver PRIVATE ${SRT_INCLUDE_DIR})
            target_link_libraries(PlaylinkReceiver PRIVATE ${SRT_LIBRARY})
        else()
            message(FATAL_ERROR "ENABLE_SRT is ON, but libsrt headers/library were not found. Check the vcpkg libsrt installation and CMake search paths.")
        endif()
    endif()
endif()

if(ENABLE_FFMPEG)
    find_path(FFMPEG_INCLUDE_DIR libavcodec/avcodec.h HINTS "${PLAYLINK_FFMPEG_ROOT}/include")
    find_library(AVCODEC_LIBRARY NAMES avcodec HINTS "${PLAYLINK_FFMPEG_ROOT}/lib")
    find_library(AVFORMAT_LIBRARY NAMES avformat HINTS "${PLAYLINK_FFMPEG_ROOT}/lib")
    find_library(AVUTIL_LIBRARY NAMES avutil HINTS "${PLAYLINK_FFMPEG_ROOT}/lib")
    find_library(SWSCALE_LIBRARY NAMES swscale HINTS "${PLAYLINK_FFMPEG_ROOT}/lib")
    find_library(SWRESAMPLE_LIBRARY NAMES swresample HINTS "${PLAYLINK_FFMPEG_ROOT}/lib")
    find_path(SWSCALE_INCLUDE_DIR libswscale/swscale.h HINTS "${PLAYLINK_FFMPEG_ROOT}/include")
    if(FFMPEG_INCLUDE_DIR AND SWSCALE_INCLUDE_DIR AND AVCODEC_LIBRARY AND AVFORMAT_LIBRARY AND AVUTIL_LIBRARY AND SWSCALE_LIBRARY AND SWRESAMPLE_LIBRARY)
        set(PLAYLINK_ACTIVE_FFMPEG ON)
        target_compile_definitions(PlaylinkReceiver PRIVATE PLAYLINK_HAS_FFMPEG)
        target_include_directories(PlaylinkReceiver PRIVATE ${FFMPEG_INCLUDE_DIR} ${SWSCALE_INCLUDE_DIR})
        target_link_libraries(PlaylinkReceiver PRIVATE ${AVFORMAT_LIBRARY} ${AVCODEC_LIBRARY} ${AVUTIL_LIBRARY} ${SWSCALE_LIBRARY} ${SWRESAMPLE_LIBRARY})
    else()
        message(FATAL_ERROR "ENABLE_FFMPEG is ON, but FFmpeg headers/libraries were not found. Check the vcpkg FFmpeg installation and CMake search paths.")
    endif()
endif()

if(PLAYLINK_ACTIVE_FFMPEG)
    find_package(ZLIB REQUIRED)
    add_executable(PlaylinkAvPipelineIntegrationTests
        tests/AvPipelineIntegrationTests.cpp
        src/ingest/MpegTsDemuxer.cpp
        src/decode/FrameDecoder.cpp
        src/decode/AudioDecoder.cpp
        src/pipeline/VideoIngestPipeline.cpp)
    target_include_directories(PlaylinkAvPipelineIntegrationTests PRIVATE
        src ${FFMPEG_INCLUDE_DIR} ${SWSCALE_INCLUDE_DIR})
    target_compile_definitions(PlaylinkAvPipelineIntegrationTests PRIVATE
        PLAYLINK_HAS_FFMPEG
        PLAYLINK_TEST_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/av_sync_fixture.ts.gz")
    target_link_libraries(PlaylinkAvPipelineIntegrationTests PRIVATE
        ${AVFORMAT_LIBRARY} ${AVCODEC_LIBRARY} ${AVUTIL_LIBRARY}
        ${SWSCALE_LIBRARY} ${SWRESAMPLE_LIBRARY} ZLIB::ZLIB)
    add_test(NAME PlaylinkAvPipelineIntegrationTests
             COMMAND PlaylinkAvPipelineIntegrationTests)
endif()

if(ENABLE_NDI)
    find_path(NDI_INCLUDE_DIR Processing.NDI.Lib.h HINTS "${PLAYLINK_NDI_ROOT}/include")
    find_library(NDI_LIBRARY NAMES Processing.NDI.Lib.x64 Processing.NDI.Lib HINTS "${PLAYLINK_NDI_ROOT}/lib/x64" "${PLAYLINK_NDI_ROOT}/lib")
    if(NDI_INCLUDE_DIR AND NDI_LIBRARY)
        set(PLAYLINK_ACTIVE_NDI ON)
        target_compile_definitions(PlaylinkReceiver PRIVATE PLAYLINK_HAS_NDI)
        target_include_directories(PlaylinkReceiver PRIVATE ${NDI_INCLUDE_DIR})
        target_link_libraries(PlaylinkReceiver PRIVATE ${NDI_LIBRARY})
    else()
        message(WARNING "ENABLE_NDI is ON, but NDI SDK headers/library were not found; building NDI output in fallback mode.")
    endif()
endif()

if(ENABLE_DECKLINK)
    find_path(DECKLINK_INCLUDE_DIR DeckLinkAPI.h
        HINTS
            "${PLAYLINK_DECKLINK_ROOT}/Win/include"
            "${PLAYLINK_DECKLINK_ROOT}/include")
    find_library(DECKLINK_LIBRARY
        NAMES DeckLinkAPI
        HINTS
            "${PLAYLINK_DECKLINK_ROOT}/Win/lib/x64"
            "${PLAYLINK_DECKLINK_ROOT}/Win/lib"
            "${PLAYLINK_DECKLINK_ROOT}/lib/x64"
            "${PLAYLINK_DECKLINK_ROOT}/lib")
    if(DECKLINK_INCLUDE_DIR AND DECKLINK_LIBRARY)
        set(PLAYLINK_ACTIVE_DECKLINK ON)
        target_compile_definitions(PlaylinkReceiver PRIVATE PLAYLINK_HAS_DECKLINK)
        target_include_directories(PlaylinkReceiver PRIVATE ${DECKLINK_INCLUDE_DIR})
        target_link_libraries(PlaylinkReceiver PRIVATE ${DECKLINK_LIBRARY})
    else()
        message(WARNING "ENABLE_DECKLINK is ON, but the DeckLink SDK headers and/or x64 import library were not found; building DeckLink output in fallback mode.")
    endif()
endif()

if(WIN32)
    target_compile_definitions(PlaylinkReceiver PRIVATE PLAYLINK_PLATFORM_WINDOWS)
    target_link_libraries(PlaylinkReceiver PRIVATE Crypt32 ole32 uuid)
    if(ENABLE_SRT AND PLAYLINK_ACTIVE_SRT)
        target_link_libraries(PlaylinkReceiver PRIVATE ws2_32)
    endif()
    if(ENABLE_DECKLINK AND PLAYLINK_ACTIVE_DECKLINK)
        target_link_libraries(PlaylinkReceiver PRIVATE ole32 oleaut32)
    endif()
endif()

if(PLAYLINK_ACTIVE_SRT)
    target_compile_definitions(PlaylinkReceiverDiagnostics PRIVATE PLAYLINK_HAS_SRT)
endif()
if(PLAYLINK_ACTIVE_FFMPEG)
    target_compile_definitions(PlaylinkReceiverDiagnostics PRIVATE PLAYLINK_HAS_FFMPEG)
endif()
if(PLAYLINK_ACTIVE_NDI)
    target_compile_definitions(PlaylinkReceiverDiagnostics PRIVATE PLAYLINK_HAS_NDI)
endif()
if(PLAYLINK_ACTIVE_DECKLINK)
    target_compile_definitions(PlaylinkReceiverDiagnostics PRIVATE PLAYLINK_HAS_DECKLINK)
endif()

message(STATUS "PlaylinkReceiver modules -> SRT=${PLAYLINK_ACTIVE_SRT} (opt=${ENABLE_SRT}), FFMPEG=${PLAYLINK_ACTIVE_FFMPEG} (opt=${ENABLE_FFMPEG}), NDI=${PLAYLINK_ACTIVE_NDI} (opt=${ENABLE_NDI}), DECKLINK=${PLAYLINK_ACTIVE_DECKLINK} (opt=${ENABLE_DECKLINK})")

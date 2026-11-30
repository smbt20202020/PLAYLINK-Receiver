cmake_minimum_required(VERSION 3.21)

project(PlaylinkReceiver VERSION 0.5.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(ENABLE_SRT "Enable real libsrt transport support" OFF)
option(ENABLE_FFMPEG "Enable real FFmpeg video decoding support" OFF)
option(ENABLE_DECKLINK "Enable Blackmagic DeckLink output module" OFF)
option(ENABLE_NDI "Enable NDI output module" OFF)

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
    src/ingest/SrtIngestEngine.hpp
    src/ingest/SrtIngestEngine.cpp
)

set(DECODE_SOURCES
    src/decode/FrameDecoder.hpp
    src/decode/FrameDecoder.cpp
)

set(OUTPUT_SOURCES
    src/output/OutputDevice.hpp
    src/output/OutputDevices.hpp
    src/output/OutputDevices.cpp
)

add_executable(PlaylinkReceiver
    src/main.cpp
    ${CORE_SOURCES}
    ${INGEST_SOURCES}
    ${DECODE_SOURCES}
    ${OUTPUT_SOURCES}
)

target_include_directories(PlaylinkReceiver PRIVATE src)

if(ENABLE_SRT)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(SRT QUIET srt)
    endif()
    if(SRT_FOUND)
        target_compile_definitions(PlaylinkReceiver PRIVATE PLAYLINK_HAS_SRT)
        target_include_directories(PlaylinkReceiver PRIVATE ${SRT_INCLUDE_DIRS})
        target_link_libraries(PlaylinkReceiver PRIVATE ${SRT_LIBRARIES})
    else()
        find_path(SRT_INCLUDE_DIR srt/srt.h)
        find_library(SRT_LIBRARY NAMES srt srt_static)
        if(SRT_INCLUDE_DIR AND SRT_LIBRARY)
            target_compile_definitions(PlaylinkReceiver PRIVATE PLAYLINK_HAS_SRT)
            target_include_directories(PlaylinkReceiver PRIVATE ${SRT_INCLUDE_DIR})
            target_link_libraries(PlaylinkReceiver PRIVATE ${SRT_LIBRARY})
        else()
            message(WARNING "ENABLE_SRT is ON, but libsrt headers/library were not found; building without native SRT.")
        endif()
    endif()
endif()

if(ENABLE_FFMPEG)
    find_path(FFMPEG_INCLUDE_DIR libavcodec/avcodec.h)
    find_library(AVCODEC_LIBRARY NAMES avcodec)
    find_library(AVUTIL_LIBRARY NAMES avutil)
    if(FFMPEG_INCLUDE_DIR AND AVCODEC_LIBRARY AND AVUTIL_LIBRARY)
        target_compile_definitions(PlaylinkReceiver PRIVATE PLAYLINK_HAS_FFMPEG)
        target_include_directories(PlaylinkReceiver PRIVATE ${FFMPEG_INCLUDE_DIR})
        target_link_libraries(PlaylinkReceiver PRIVATE ${AVCODEC_LIBRARY} ${AVUTIL_LIBRARY})
    else()
        message(WARNING "ENABLE_FFMPEG is ON, but FFmpeg headers/libraries were not found; building decoder in fallback mode.")
    endif()
endif()

if(ENABLE_NDI)
    find_path(NDI_INCLUDE_DIR Processing.NDI.Lib.h)
    find_library(NDI_LIBRARY NAMES Processing.NDI.Lib.x64 Processing.NDI.Lib)
    if(NDI_INCLUDE_DIR AND NDI_LIBRARY)
        target_compile_definitions(PlaylinkReceiver PRIVATE PLAYLINK_HAS_NDI)
        target_include_directories(PlaylinkReceiver PRIVATE ${NDI_INCLUDE_DIR})
        target_link_libraries(PlaylinkReceiver PRIVATE ${NDI_LIBRARY})
    else()
        message(WARNING "ENABLE_NDI is ON, but NDI SDK headers/library were not found; building NDI output in fallback mode.")
    endif()
endif()

if(ENABLE_DECKLINK)
    find_path(DECKLINK_INCLUDE_DIR DeckLinkAPI.h)
    if(DECKLINK_INCLUDE_DIR)
        target_compile_definitions(PlaylinkReceiver PRIVATE PLAYLINK_HAS_DECKLINK)
        target_include_directories(PlaylinkReceiver PRIVATE ${DECKLINK_INCLUDE_DIR})
    else()
        message(WARNING "ENABLE_DECKLINK is ON, but DeckLink SDK headers were not found; building DeckLink output in fallback mode.")
    endif()
endif()

if(WIN32)
    target_compile_definitions(PlaylinkReceiver PRIVATE PLAYLINK_PLATFORM_WINDOWS)
    target_link_libraries(PlaylinkReceiver PRIVATE Crypt32)
    if(ENABLE_SRT AND PLAYLINK_HAS_SRT)
        target_link_libraries(PlaylinkReceiver PRIVATE ws2_32)
    endif()
endif()

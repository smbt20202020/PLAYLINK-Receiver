cmake_minimum_required(VERSION 3.21)

project(PlaylinkReceiver VERSION 0.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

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

add_executable(PlaylinkReceiver
    src/main.cpp
    ${CORE_SOURCES}
    ${INGEST_SOURCES}
)

target_include_directories(PlaylinkReceiver PRIVATE src)

if(WIN32)
    target_compile_definitions(PlaylinkReceiver PRIVATE PLAYLINK_PLATFORM_WINDOWS)
    target_link_libraries(PlaylinkReceiver PRIVATE Crypt32)
endif()

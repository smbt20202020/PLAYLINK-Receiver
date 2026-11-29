cmake_minimum_required(VERSION 3.21)

project(PlaylinkReceiver VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# خيارات المكونات المعيارية (يمكن تفعيل أو تعطيل بطاقة DeckLink حسب التوفر)
option(ENABLE_DECKLINK "Enable Blackmagic DeckLink output module" OFF)
option(ENABLE_NDI "Enable NDI output module" OFF)

add_executable(PlaylinkReceiver
    src/main.cpp
)

target_include_directories(PlaylinkReceiver PRIVATE src)

if(WIN32)
    target_compile_definitions(PlaylinkReceiver PRIVATE PLAYLINK_PLATFORM_WINDOWS)
endif()

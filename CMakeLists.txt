cmake_minimum_required(VERSION 3.21)
project(PlaylinkReceiver VERSION 0.6.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(ENABLE_NDI "Enable NDI video/audio output" OFF)
option(ENABLE_DECKLINK "Enable Blackmagic DeckLink SDI output" OFF)

# تحديد مسار Dear ImGui
if(DEFINED ENV{IMGUI_DIR})
    set(IMGUI_ROOT "$ENV{IMGUI_DIR}")
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
    set(IMGUI_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
elseif(EXISTS "C:/imgui")
    set(IMGUI_ROOT "C:/imgui")
endif()

if(NOT DEFINED IMGUI_ROOT OR NOT EXISTS "${IMGUI_ROOT}/imgui.h")
    message(FATAL_ERROR "Dear ImGui not found. Set IMGUI_DIR or place ImGui in third_party/imgui or C:/imgui.")
endif()

set(IMGUI_SOURCES
    "${IMGUI_ROOT}/imgui.cpp"
    "${IMGUI_ROOT}/imgui_draw.cpp"
    "${IMGUI_ROOT}/imgui_tables.cpp"
    "${IMGUI_ROOT}/imgui_widgets.cpp"
    "${IMGUI_ROOT}/backends/imgui_impl_win32.cpp"
    "${IMGUI_ROOT}/backends/imgui_impl_dx11.cpp"
)

add_executable(PlaylinkReceiver WIN32
    src/main.cpp
    ${IMGUI_SOURCES}
)

target_include_directories(PlaylinkReceiver PRIVATE
    "${IMGUI_ROOT}"
    "${IMGUI_ROOT}/backends"
)

# ربط FFmpeg
if(DEFINED ENV{FFMPEG_ROOT})
    set(FFMPEG_DIR "$ENV{FFMPEG_ROOT}")
elseif(EXISTS "C:/ffmpeg")
    set(FFMPEG_DIR "C:/ffmpeg")
endif()

if(DEFINED FFMPEG_DIR AND EXISTS "${FFMPEG_DIR}/include")
    target_include_directories(PlaylinkReceiver PRIVATE "${FFMPEG_DIR}/include")
    target_link_directories(PlaylinkReceiver PRIVATE "${FFMPEG_DIR}/lib")
    target_link_libraries(PlaylinkReceiver PRIVATE
        avformat
        avcodec
        avutil
        swscale
        swresample
    )
endif()

# مكتبات Windows و DirectX 11
if(WIN32)
    target_link_libraries(PlaylinkReceiver PRIVATE
        d3d11
        dxgi
        ws2_32
        Crypt32
        ole32
        shell32
    )
endif()

# ربط NDI SDK عند التفعيل
if(ENABLE_NDI)
    target_compile_definitions(PlaylinkReceiver PRIVATE ENABLE_NDI=1)
    if(DEFINED ENV{NDI_SDK_DIR})
        target_include_directories(PlaylinkReceiver PRIVATE "$ENV{NDI_SDK_DIR}/include")
        if(CMAKE_SIZEOF_VOID_P EQUAL 8)
            target_link_directories(PlaylinkReceiver PRIVATE "$ENV{NDI_SDK_DIR}/lib/x64")
            target_link_libraries(PlaylinkReceiver PRIVATE Processing.NDI.Lib.x64)
        else()
            target_link_directories(PlaylinkReceiver PRIVATE "$ENV{NDI_SDK_DIR}/lib/x86")
            target_link_libraries(PlaylinkReceiver PRIVATE Processing.NDI.Lib.x86)
        endif()
    endif()
endif()

# ربط Blackmagic DeckLink SDK عند التفعيل
if(ENABLE_DECKLINK)
    target_compile_definitions(PlaylinkReceiver PRIVATE ENABLE_DECKLINK=1)
    if(DEFINED ENV{DECKLINK_SDK_DIR})
        target_include_directories(PlaylinkReceiver PRIVATE "$ENV{DECKLINK_SDK_DIR}/Win/include")
    endif()
endif()

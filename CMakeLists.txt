cmake_minimum_required(VERSION 3.20)
project(PingNeko VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(SOURCES
    src/main.cpp
    src/config.cpp
    src/net_monitor.cpp
    src/proxy_monitor.cpp
    src/latency_probe.cpp
    src/taskbar_dock.cpp
    src/graph_window.cpp
    src/neko_renderer.cpp
    src/overlay_window.cpp
    resources/app.rc
)

add_executable(PingNeko WIN32 ${SOURCES})

target_include_directories(PingNeko PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(PingNeko PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
)

if (MINGW)
    target_compile_options(PingNeko PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
    target_link_options(PingNeko PRIVATE
        -static
        -municode
        -s
    )
elseif (MSVC)
    target_compile_options(PingNeko PRIVATE /O2 /W4 /utf-8)
    target_link_options(PingNeko PRIVATE /MANIFEST:NO)
endif()

target_link_libraries(PingNeko PRIVATE
    user32
    gdi32
    gdiplus
    shell32
    shlwapi
    advapi32
    pdh
    dwmapi
    winhttp
    iphlpapi
    ws2_32
    psapi
    tdh
    ole32
    comctl32
)

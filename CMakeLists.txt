cmake_minimum_required(VERSION 4.3)
project(BedrockMCP LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static CRT so the payload does not depend on whatever runtime DLLs the game ships.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(FetchContent)

set(FASTMCPP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(FASTMCPP_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(FASTMCPP_BUILD_CLI OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    fastmcpp
    GIT_REPOSITORY https://github.com/0xeb/fastmcpp.git
    GIT_TAG v3.4.7
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(fastmcpp)

add_executable(bedrock_mcp_host
    src/host/main.cpp
    src/host/host_config.cpp
    src/common/tool_specs.cpp
)
target_link_libraries(bedrock_mcp_host PRIVATE fastmcpp_core)
target_include_directories(bedrock_mcp_host PRIVATE src/common)

if(NOT WIN32)
    target_sources(bedrock_mcp_host PRIVATE src/host/game_control_linux.cpp)
    return()
endif()

target_sources(bedrock_mcp_host PRIVATE
    src/host/game_control_windows.cpp
    src/injector/inject.cpp
    src/payload/game_window.cpp
)
target_link_libraries(bedrock_mcp_host PRIVATE advapi32 shell32 ole32)
target_include_directories(bedrock_mcp_host PRIVATE src/injector src/payload)
target_compile_definitions(bedrock_mcp_host PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)

add_executable(bedrock_mcp_injector
    src/injector/main.cpp
    src/injector/inject.cpp
    src/payload/game_window.cpp
)
target_link_libraries(bedrock_mcp_injector PRIVATE advapi32)
target_include_directories(bedrock_mcp_injector PRIVATE src/payload)

FetchContent_Declare(
    minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG v1.3.4
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(minhook)

add_library(bedrock_mcp SHARED
    src/common/tool_specs.cpp
    src/payload/dllmain.cpp
    src/payload/config.cpp
    src/payload/game_window.cpp
    src/payload/input.cpp
    src/payload/background.cpp
    src/payload/game_mouse.cpp
    src/payload/feed.cpp
    src/payload/sigscan.cpp
    src/payload/capture.cpp
    src/payload/swapchain_capture.cpp
)
target_link_libraries(bedrock_mcp PRIVATE
    fastmcpp_core
    minhook
    d3d11 d3d12 dxgi windowscodecs runtimeobject
    ole32 oleaut32 shell32 crypt32 psapi comctl32)
target_include_directories(bedrock_mcp PRIVATE ${minhook_SOURCE_DIR}/include src/common)
# windows.h would otherwise pull in winsock.h, which conflicts with httplib's winsock2.h.
target_compile_definitions(bedrock_mcp PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)

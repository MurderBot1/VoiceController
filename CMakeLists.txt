cmake_minimum_required(VERSION 3.24)

# Version is injected by CI (-DVC_VERSION=0.1.<run>); local builds use 0.0.0-dev.
set(VC_VERSION "0.0.0" CACHE STRING "Application version (MAJOR.MINOR.PATCH)")
project(VoiceController VERSION ${VC_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Static CRT so the exe has no VC++ redistributable dependency.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

configure_file(src/version.h.in ${CMAKE_BINARY_DIR}/generated/version.h @ONLY)

add_executable(VoiceController WIN32
    src/main.cpp
    resources/app.rc
)
target_include_directories(VoiceController PRIVATE src ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(VoiceController PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(VoiceController PRIVATE user32 shell32 gdi32)

if(MSVC)
    target_compile_options(VoiceController PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
    target_link_options(VoiceController PRIVATE /MANIFEST:NO)
endif()

cmake_minimum_required(VERSION 3.24)

# Version is injected by CI (-DVC_VERSION=0.1.<run>); local builds use 0.0.0 (dev, never auto-updates).
set(VC_VERSION "0.0.0" CACHE STRING "Application version (MAJOR.MINOR.PATCH)")
project(VoiceController VERSION ${VC_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Static CRT so the exe has no VC++ redistributable dependency.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(FetchContent)
FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
FetchContent_MakeAvailable(nlohmann_json)
# sherpa-onnx C API (headers + import lib only). The DLLs are NOT bundled: the exe delay-loads them from a
# runtime "pack" that is downloaded on first run (CPU / CUDA / DirectML), keeping the release a single exe.
set(SHERPA_VERSION "2.0.4")
FetchContent_Declare(sherpa
    URL https://github.com/k2-fsa/sherpa-onnx/releases/download/v${SHERPA_VERSION}/sherpa-onnx-v${SHERPA_VERSION}-win-x64-shared-MT-Release.tar.bz2)
FetchContent_MakeAvailable(sherpa)

configure_file(src/version.h.in ${CMAKE_BINARY_DIR}/generated/version.h @ONLY)

file(GLOB_RECURSE VC_SOURCES CONFIGURE_DEPENDS src/*.cpp)
list(FILTER VC_SOURCES EXCLUDE REGEX "src/main\\.cpp$")

# Everything except main.cpp lives in a library so tests can link it.
add_library(vc_core STATIC ${VC_SOURCES})
target_include_directories(vc_core PUBLIC src ${CMAKE_BINARY_DIR}/generated ${sherpa_SOURCE_DIR}/include)
target_compile_definitions(vc_core PUBLIC SHERPA_ONNX_BUILD_SHARED_LIBS UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_link_libraries(vc_core PUBLIC nlohmann_json::nlohmann_json
    user32 shell32 gdi32 ole32 oleaut32 advapi32 winhttp bcrypt d2d1 dwrite dxgi
    winmm shlwapi comctl32 uxtheme uuid crypt32)
target_link_libraries(vc_core PUBLIC ${sherpa_SOURCE_DIR}/lib/sherpa-onnx-c-api.lib delayimp)
target_link_options(vc_core INTERFACE /DELAYLOAD:sherpa-onnx-c-api.dll)
if(MSVC)
    target_compile_options(vc_core PUBLIC /W4 /permissive- /utf-8 /Zc:__cplusplus /wd4996)
endif()

add_executable(VoiceController WIN32 src/main.cpp resources/app.rc)
target_link_libraries(VoiceController PRIVATE vc_core)
if(MSVC)
    target_link_options(VoiceController PRIVATE /MANIFEST:NO)
endif()

enable_testing()
file(GLOB VC_TEST_SOURCES CONFIGURE_DEPENDS tests/*.cpp)
add_executable(vc_tests ${VC_TEST_SOURCES})
target_link_libraries(vc_tests PRIVATE vc_core)
add_test(NAME vc_tests COMMAND vc_tests)

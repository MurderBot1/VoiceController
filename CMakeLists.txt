cmake_minimum_required(VERSION 3.24)

# Version is injected by CI (-DVC_VERSION=0.1.<run>); local builds use 0.0.0 (dev, never auto-updates).
set(VC_VERSION "0.0.0" CACHE STRING "Application version (MAJOR.MINOR.PATCH)")
project(VoiceController VERSION ${VC_VERSION} LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Static CRT so the exe has no VC++ redistributable dependency.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(FetchContent)
FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
FetchContent_MakeAvailable(nlohmann_json)
if(WIN32)
# sherpa-onnx C API (headers + import lib only). The DLLs are NOT bundled: the exe delay-loads them from a
# runtime "pack" that is downloaded on first run (CPU / CUDA / DirectML), keeping the release a single exe.
set(SHERPA_VERSION "2.0.4")
FetchContent_Declare(sherpa
    URL https://github.com/k2-fsa/sherpa-onnx/releases/download/v${SHERPA_VERSION}/sherpa-onnx-v${SHERPA_VERSION}-win-x64-shared-MT-Release.tar.bz2)
FetchContent_MakeAvailable(sherpa)
endif()

include(cmake/libgit2.cmake)
if(WIN32)
include(cmake/miniz.cmake)
include(cmake/libarchive.cmake)
include(cmake/winget.cmake)
endif()

configure_file(src/version.h.in ${CMAKE_BINARY_DIR}/generated/version.h @ONLY)

if(WIN32)
file(GLOB_RECURSE VC_SOURCES CONFIGURE_DEPENDS src/*.cpp)
list(FILTER VC_SOURCES EXCLUDE REGEX "src/main\\.cpp$")
# macOS/Linux-only and portable-front-end files never belong to the Windows app (see the portable build below).
list(FILTER VC_SOURCES EXCLUDE REGEX "src/portable/|src/main_cli\\.cpp$|src/tools/(portable_tools|builtin_portable|builtin_unix)\\.cpp$")
# macOS/Linux-only code lives in these directories and is never part of the Windows build
list(FILTER VC_SOURCES EXCLUDE REGEX "src/(qt|mac|linux|posix)/")

# Everything except main.cpp lives in a library so tests can link it.
add_library(vc_core STATIC ${VC_SOURCES})
target_include_directories(vc_core PUBLIC src ${CMAKE_BINARY_DIR}/generated ${sherpa_SOURCE_DIR}/include)
target_include_directories(vc_core SYSTEM PRIVATE ${VC_WINGET_GEN})
target_link_libraries(vc_core PUBLIC vc_libarchive vc_libgit2 vc_miniz wbemuuid windowsapp)
target_sources(vc_core INTERFACE ${CMAKE_BINARY_DIR}/generated/winget_metadata.rc)  # into the exes that link it
target_compile_definitions(vc_core PUBLIC SHERPA_ONNX_BUILD_SHARED_LIBS UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_link_libraries(vc_core PUBLIC nlohmann_json::nlohmann_json
    user32 shell32 gdi32 ole32 oleaut32 advapi32 winhttp bcrypt d2d1 dwrite dxgi
    winmm shlwapi comctl32 uxtheme uuid crypt32)
target_link_libraries(vc_core PUBLIC ${sherpa_SOURCE_DIR}/lib/sherpa-onnx-c-api.lib delayimp)
target_link_options(vc_core INTERFACE /DELAYLOAD:sherpa-onnx-c-api.dll)
# Screen recording: Windows N editions have no Media Foundation, and the app must still start there.
target_link_options(vc_core INTERFACE /DELAYLOAD:mfplat.dll /DELAYLOAD:mfreadwrite.dll)
if(MSVC)
    target_compile_options(vc_core PUBLIC /W4 /permissive- /utf-8 /Zc:__cplusplus /wd4996)
endif()

add_executable(VoiceController WIN32 src/main.cpp resources/app.rc)
target_link_libraries(VoiceController PRIVATE vc_core)
if(MSVC)
    target_link_options(VoiceController PRIVATE /MANIFEST:NO)
endif()
endif()

enable_testing()
if(WIN32)
file(GLOB VC_TEST_SOURCES CONFIGURE_DEPENDS tests/*.cpp tests/core/*.cpp)
add_executable(vc_tests ${VC_TEST_SOURCES})
target_link_libraries(vc_tests PRIVATE vc_core)
target_compile_definitions(vc_tests PRIVATE VC_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME vc_tests COMMAND vc_tests)
endif()

# ---------------------------------------------------------------------------------------------------------------
# Portable core: the platform-independent part (agent, providers, tools registry, config, HTTP, hashing, secrets)
# plus the console app. Default build on macOS/Linux; on Windows an extra target (not part of "all"):
#   cmake --build build --config Release --target voicecontroller_cli vc_portable_tests
# ---------------------------------------------------------------------------------------------------------------
set(VC_PORTABLE_SOURCES
    src/util.cpp
    src/agent/history.cpp src/agent/runner.cpp src/agent/skills.cpp
    src/agent/providers/convert.cpp src/agent/providers/providers.cpp src/agent/providers/model_manager.cpp
    src/app/config.cpp src/app/secrets_file.cpp src/dictation/dictation.cpp
    src/hw/backend_select.cpp
    src/net/sha256_portable.cpp
    src/tools/registry.cpp src/tools/selector.cpp src/tools/skills_tool.cpp src/tools/create_tool.cpp src/tools/portable_tools.cpp src/tools/builtin_portable.cpp
    src/agent/memory.cpp src/agent/routines.cpp src/agent/routine_scheduler.cpp src/tools/invoke.cpp
    src/agent/teach.cpp
    src/tools/memory_tools.cpp src/tools/routine_tools.cpp
    src/tools/mcp_client.cpp src/tools/mcp.cpp
    src/tools/timer_logic.cpp src/tools/timers.cpp
    src/tools/dev_projects.cpp src/tools/dev_tools.cpp src/tools/dev_git.cpp src/tools/dev_github.cpp
    src/tools/capture_command.cpp)
file(GLOB VC_PORTABLE_PLATFORM CONFIGURE_DEPENDS src/platform/*.cpp)   # process.cpp, sysinfo.cpp, ...
list(APPEND VC_PORTABLE_SOURCES ${VC_PORTABLE_PLATFORM})
if(EXISTS ${CMAKE_SOURCE_DIR}/src/tools/plugins.cpp)
    list(APPEND VC_PORTABLE_SOURCES src/tools/plugins.cpp)
endif()
if(WIN32)
    list(APPEND VC_PORTABLE_SOURCES src/net/http.cpp src/net/hash.cpp src/app/secrets.cpp)
else()
    list(APPEND VC_PORTABLE_SOURCES src/portable/http_curl.cpp src/portable/hash_posix.cpp src/portable/secrets_posix.cpp)
endif()

set(VC_PORTABLE_EXCLUDE "")
if(WIN32)
    set(VC_PORTABLE_EXCLUDE EXCLUDE_FROM_ALL)
endif()
add_library(vc_portable_core STATIC ${VC_PORTABLE_EXCLUDE} ${VC_PORTABLE_SOURCES})
target_include_directories(vc_portable_core PUBLIC src ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(vc_portable_core PUBLIC nlohmann_json::nlohmann_json vc_libgit2)
if(WIN32)
    target_compile_definitions(vc_portable_core PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(vc_portable_core PUBLIC user32 shell32 ole32 advapi32 winhttp bcrypt)
    if(MSVC)
        target_compile_options(vc_portable_core PUBLIC /W4 /permissive- /utf-8 /Zc:__cplusplus /wd4996)
    endif()
else()
    find_package(CURL REQUIRED)
    find_package(Threads REQUIRED)
    target_link_libraries(vc_portable_core PUBLIC CURL::libcurl Threads::Threads)
    if(APPLE)  # API keys in the keychain
        target_link_libraries(vc_portable_core PUBLIC "-framework Security" "-framework CoreFoundation")
    else()     # libsecret is loaded at run time
        target_link_libraries(vc_portable_core PUBLIC ${CMAKE_DL_LIBS})
    endif()
    target_compile_options(vc_portable_core PUBLIC -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
endif()

add_executable(voicecontroller_cli ${VC_PORTABLE_EXCLUDE} src/main_cli.cpp)
target_link_libraries(voicecontroller_cli PRIVATE vc_portable_core)

# Portable tests: everything that does not need Windows-only code, plus tests/portable/*.cpp.
set(VC_PORTABLE_TEST_SOURCES
    tests/test_main.cpp tests/test_agent.cpp tests/test_history.cpp tests/test_skills.cpp tests/test_util.cpp
    tests/test_process.cpp tests/test_plugins.cpp tests/test_create_tool.cpp
    tests/test_memory_routines.cpp tests/test_images.cpp tests/test_dictation.cpp tests/test_mcp.cpp
    tests/test_selector.cpp tests/test_timers.cpp
    tests/test_dev_tools.cpp
    tests/test_teach.cpp tests/test_capture_command.cpp)
file(GLOB VC_PORTABLE_NEW_TESTS CONFIGURE_DEPENDS tests/portable/*.cpp)
list(APPEND VC_PORTABLE_TEST_SOURCES ${VC_PORTABLE_NEW_TESTS})
add_executable(vc_portable_tests ${VC_PORTABLE_EXCLUDE} ${VC_PORTABLE_TEST_SOURCES})
target_link_libraries(vc_portable_tests PRIVATE vc_portable_core)
target_include_directories(vc_portable_tests PRIVATE tests)
add_test(NAME vc_portable_tests COMMAND vc_portable_tests)

# ---- macOS / Linux platform modules ---------------------------------------------------------------------------
# Each file cmake/modules/*.cmake is included here (non-Windows only). A module appends its sources to VC_UNIX_SOURCES,
# libraries to VC_UNIX_LIBS and may define extra targets (e.g. the Qt app). This lets many people add platform code without
# editing this file. See docs/XPLAT_ARCHITECTURE.md.
if(NOT WIN32)
    set(VC_UNIX_SOURCES "")
    set(VC_UNIX_LIBS "")
    set(VC_UNIX_DEFS "")
    file(GLOB VC_UNIX_MODULES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/cmake/modules/*.cmake)
    foreach(m ${VC_UNIX_MODULES})
        include(${m})
    endforeach()
    if(VC_UNIX_SOURCES)
        add_library(vc_unix_platform STATIC ${VC_UNIX_SOURCES})
        target_include_directories(vc_unix_platform PUBLIC src ${CMAKE_BINARY_DIR}/generated)
        target_compile_definitions(vc_unix_platform PUBLIC ${VC_UNIX_DEFS})
        target_link_libraries(vc_unix_platform PUBLIC vc_portable_core ${VC_UNIX_LIBS})
    endif()
endif()

# Speech engine, provisioning and hardware detection for macOS/Linux (A06 speech-unix).
# The sherpa-onnx runtime libraries are NOT linked: src/posix/speech_engine_unix.cpp dlopens the pack's
# libonnxruntime and libsherpa-onnx-c-api at run time (see src/posix/provision_unix.cpp for the downloadable packs).
# Only the C API header (for the config struct layouts) is fetched here, pinned to the same release as the packs.

set(_vc_sherpa_version "2.0.4")
set(_vc_sherpa_header "${CMAKE_BINARY_DIR}/generated/sherpa-onnx/c-api/c-api.h")
if(NOT EXISTS "${_vc_sherpa_header}")
    file(DOWNLOAD
        "https://raw.githubusercontent.com/k2-fsa/sherpa-onnx/v${_vc_sherpa_version}/sherpa-onnx/c-api/c-api.h"
        "${_vc_sherpa_header}"
        EXPECTED_HASH SHA256=584fab7e0a2e5efc2655fcf181f5949bf2fb506fbec0994c042cdf57b3ed277b
        TLS_VERIFY ON
        STATUS _vc_sherpa_header_status)
    list(GET _vc_sherpa_header_status 0 _vc_sherpa_header_code)
    if(NOT _vc_sherpa_header_code EQUAL 0)
        file(REMOVE "${_vc_sherpa_header}")
        list(GET _vc_sherpa_header_status 1 _vc_sherpa_header_msg)
        message(FATAL_ERROR "Could not download the sherpa-onnx v${_vc_sherpa_version} C API header: ${_vc_sherpa_header_msg}")
    endif()
endif()
# The header lives under ${CMAKE_BINARY_DIR}/generated, which is already a public include dir of vc_unix_platform
# and vc_portable_core (CMakeLists.txt), so no extra target_include_directories is needed.

set(VC_UNIX_SOURCES ${VC_UNIX_SOURCES}
    src/posix/speech_engine_unix.cpp
    src/posix/provision_unix.cpp
    src/posix/gpu_detect_unix.cpp)

list(APPEND VC_UNIX_LIBS ${CMAKE_DL_LIBS} Threads::Threads)

# Headless tests for the pure provisioning/backend-selection logic. Defined late (after vc_unix_platform exists
# in the top-level CMakeLists). QA's tests_unix.cmake may also compile tests/unix/test_provision.cpp into the shared
# unix test target; this standalone target keeps the tests running in CI even without that module.
function(_vc_speech_unix_define_tests)
    if(TARGET vc_unix_platform AND EXISTS "${CMAKE_SOURCE_DIR}/tests/unix/test_provision.cpp" AND NOT TARGET vc_speech_unix_tests)
        add_executable(vc_speech_unix_tests tests/test_main.cpp tests/unix/test_provision.cpp)
        target_link_libraries(vc_speech_unix_tests PRIVATE vc_unix_platform)
        target_include_directories(vc_speech_unix_tests PRIVATE tests)
        add_test(NAME vc_speech_unix_tests COMMAND vc_speech_unix_tests)
    endif()
endfunction()
cmake_language(DEFER CALL _vc_speech_unix_define_tests)

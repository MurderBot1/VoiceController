# Shared unix test target (A15 qa-docs): builds the non-Qt tests in tests/unix/*.cpp (plus tests/core/test_assistant.cpp,
# which is portable) into one executable, `vc_unix_tests`, and registers it with ctest.
#
# Why not literally every tests/unix/*.cpp:
#   - tests/unix/test_qt_*.cpp need a QApplication main (tests/unix/test_qt_main.cpp) and are built by
#     cmake/modules/qt.cmake as `voicecontroller_offscreen_tests`; test_qt_settings.cpp also has a dedicated
#     `vc_qt_settings_tests` target in qt_settings.cmake (with a stub theme).
#   - tests/unix/test_hotkey_mac.cpp only compiles on Apple, tests/unix/test_hotkey_linux.cpp only on Linux.
# Module-local standalone targets (vc_tools_unix_tests, vc_speech_unix_tests, ...) may also exist; this target is the
# single guaranteed one and also picks up files that have no module-local target (test_audio.cpp, test_hotkey_mac.cpp).
if(NOT WIN32)
    set(_vc_unix_test_sources
        tests/test_main.cpp
        tests/core/test_assistant.cpp
        tests/unix/test_audio.cpp
        tests/unix/test_browser_common.cpp
        tests/unix/test_installer_unix.cpp
        tests/unix/test_provision.cpp
        tests/unix/test_tools_unix.cpp
    )
    if(APPLE)
        list(APPEND _vc_unix_test_sources tests/unix/test_hotkey_mac.cpp)
    elseif(UNIX)
        list(APPEND _vc_unix_test_sources tests/unix/test_hotkey_linux.cpp)
    endif()

    set(_vc_unix_test_existing "")
    foreach(_f ${_vc_unix_test_sources})
        if(EXISTS "${CMAKE_SOURCE_DIR}/${_f}")
            list(APPEND _vc_unix_test_existing "${_f}")
        endif()
    endforeach()

    # The target links vc_unix_platform, which the top-level CMakeLists creates after all modules are included, so
    # define the target at the end of the directory scope (same pattern as the other cmake/modules fragments).
    function(_vc_unix_define_tests)
        if(NOT TARGET vc_unix_platform OR "${_vc_unix_test_existing}" STREQUAL "")
            return()
        endif()
        if(TARGET vc_unix_tests)
            return()
        endif()
        add_executable(vc_unix_tests ${_vc_unix_test_existing})
        target_link_libraries(vc_unix_tests PRIVATE vc_unix_platform)
        target_include_directories(vc_unix_tests PRIVATE tests src)
        add_test(NAME vc_unix_tests COMMAND vc_unix_tests)
        set_tests_properties(vc_unix_tests PROPERTIES TIMEOUT 300)
        message(STATUS "VoiceController tests: vc_unix_tests = ${_vc_unix_test_existing}")
    endfunction()
    cmake_language(DEFER CALL _vc_unix_define_tests)
endif()

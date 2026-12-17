# Linux global hotkey (A08 hotkey-linux): X11 XInput2 backend with evdev fallback.
# X11/XTest/XInput2 are optional: without the X11 dev headers the code still compiles (VC_HAVE_X11 not defined)
# and the factory falls back to evdev (which needs only Linux kernel headers).
if(UNIX AND NOT APPLE)
    list(APPEND VC_UNIX_SOURCES
        src/linux/hotkey_linux.cpp
        src/linux/hotkey_x11.cpp
        src/linux/hotkey_evdev.cpp
    )

    find_package(X11 QUIET)
    if(X11_FOUND)
        list(APPEND VC_UNIX_DEFS VC_HAVE_X11)
        if(TARGET X11::X11)
            list(APPEND VC_UNIX_LIBS X11::X11)
        else()
            list(APPEND VC_UNIX_LIBS ${X11_LIBRARIES})
        endif()
        if(X11_INCLUDE_DIR)
            include_directories(SYSTEM ${X11_INCLUDE_DIR})
        endif()
        # XInput2 (raw events) comes from libxi; XTest (replay + CI integration test) from libxtst.
        if(X11_Xi_FOUND OR TARGET X11::Xi)
            list(APPEND VC_UNIX_DEFS VC_HAVE_XINPUT2)
            if(TARGET X11::Xi)
                list(APPEND VC_UNIX_LIBS X11::Xi)
            else()
                list(APPEND VC_UNIX_LIBS ${X11_Xi_LIB})
            endif()
        endif()
        if(X11_XTest_FOUND OR TARGET X11::Xtst)
            list(APPEND VC_UNIX_DEFS VC_HAVE_XTEST)
            if(TARGET X11::Xtst)
                list(APPEND VC_UNIX_LIBS X11::Xtst)
            else()
                list(APPEND VC_UNIX_LIBS ${X11_XTest_LIB})
            endif()
        endif()
    endif()

    # Headless tests for the pure logic + Xvfb X11 integration test. Defined late (after vc_unix_platform exists in
    # the top-level CMakeLists). QA's tests_unix.cmake may also compile the same file into the shared unix test target.
    function(_vc_hotkey_linux_define_tests)
        if(TARGET vc_unix_platform AND EXISTS "${CMAKE_SOURCE_DIR}/tests/unix/test_hotkey_linux.cpp"
           AND NOT TARGET vc_hotkey_linux_tests)
            add_executable(vc_hotkey_linux_tests tests/test_main.cpp tests/unix/test_hotkey_linux.cpp)
            target_link_libraries(vc_hotkey_linux_tests PRIVATE vc_unix_platform)
            target_include_directories(vc_hotkey_linux_tests PRIVATE tests)
            add_test(NAME vc_hotkey_linux_tests COMMAND vc_hotkey_linux_tests)
        endif()
    endfunction()
    cmake_language(DEFER CALL _vc_hotkey_linux_define_tests)
endif()

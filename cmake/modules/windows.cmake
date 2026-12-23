# Windows, apps, layouts, app interaction and teach-by-doing on macOS/Linux (the Windows build has its own in
# src/tools and never compiles these).
if(NOT WIN32)
    list(APPEND VC_UNIX_SOURCES
        src/posix/desktop_tools.cpp
        src/posix/app_control_unix.cpp
        src/posix/teach_unix.cpp)
    if(APPLE)
        list(APPEND VC_UNIX_SOURCES src/mac/desktop_mac.mm)  # AppKit / ApplicationServices are linked already
    else()
        list(APPEND VC_UNIX_SOURCES
            src/linux/desktop_linux.cpp
            src/linux/desktop_x11.cpp
            src/linux/desktop_atspi.cpp
            src/linux/desktop_portal.cpp)
        list(APPEND VC_UNIX_LIBS ${CMAKE_DL_LIBS})
    endif()

    function(_vc_windows_define_tests)
        if(NOT TARGET vc_unix_platform OR TARGET vc_desktop_unix_tests)
            return()
        endif()
        add_executable(vc_desktop_unix_tests tests/test_main.cpp tests/unix/test_desktop_tools.cpp)
        target_link_libraries(vc_desktop_unix_tests PRIVATE vc_unix_platform)
        target_include_directories(vc_desktop_unix_tests PRIVATE tests src)
        add_test(NAME vc_desktop_unix_tests COMMAND vc_desktop_unix_tests)
        set_tests_properties(vc_desktop_unix_tests PROPERTIES TIMEOUT 120)
    endfunction()
    cmake_language(DEFER CALL _vc_windows_define_tests)
endif()

# System tools for macOS/Linux: timers, processes, volume/media, brightness, radios, audio devices, dark mode, power,
# lock. Registered from src/tools/builtin_unix.cpp.

list(APPEND VC_UNIX_SOURCES
    src/tools/timer_tools.cpp
    src/posix/system_tools.cpp
    src/posix/process_tools_unix.cpp)

if(APPLE)
    enable_language(OBJCXX)
    list(APPEND VC_UNIX_SOURCES src/mac/system_mac.mm)
    list(APPEND VC_UNIX_LIBS "-framework AppKit" "-framework CoreWLAN" "-framework CoreAudio" "-framework CoreServices"
                             "-framework IOKit" "-framework ApplicationServices")
elseif(UNIX)
    list(APPEND VC_UNIX_SOURCES src/linux/system_linux.cpp src/linux/pulse_linux.cpp)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        # D-Bus and GSettings (GLib/GIO). browser.cmake looks for the same package; repeating the define is harmless.
        pkg_check_modules(VC_SYSTEM_GIO QUIET IMPORTED_TARGET glib-2.0 gio-2.0)
        if(VC_SYSTEM_GIO_FOUND)
            list(APPEND VC_UNIX_DEFS VC_HAVE_GIO)
            list(APPEND VC_UNIX_LIBS PkgConfig::VC_SYSTEM_GIO)
        endif()
        # Headers only: libpulse itself is loaded at run time.
        pkg_check_modules(VC_PULSE QUIET libpulse)
        if(VC_PULSE_FOUND)
            list(APPEND VC_UNIX_DEFS VC_HAVE_PULSE)
            include_directories(SYSTEM ${VC_PULSE_INCLUDE_DIRS})
        endif()
    endif()
    if(NOT VC_SYSTEM_GIO_FOUND)
        message(WARNING "GLib/GIO not found: no radios, dark mode, power or MPRIS media control in this build")
    endif()
    if(NOT VC_PULSE_FOUND)
        message(WARNING "libpulse headers not found (libpulse-dev): no volume or audio device tools in this build")
    endif()
endif()

# Headless tests (fake backend: nothing on the machine is changed).
function(_vc_system_unix_define_tests)
    if(TARGET vc_unix_platform AND NOT TARGET vc_system_unix_tests)
        add_executable(vc_system_unix_tests tests/test_main.cpp tests/unix/test_system_unix.cpp)
        target_link_libraries(vc_system_unix_tests PRIVATE vc_unix_platform)
        target_include_directories(vc_system_unix_tests PRIVATE tests)
        add_test(NAME vc_system_unix_tests COMMAND vc_system_unix_tests)
    endif()
endfunction()
cmake_language(DEFER CALL _vc_system_unix_define_tests)

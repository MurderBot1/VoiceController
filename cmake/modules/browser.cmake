# Browser tools for macOS/Linux (A12 browser-unix): the six browser_* tools via macOS Accessibility (AXUIElement) and
# Linux AT-SPI2 (GDBus/GLib), with XTest/xdotool input fallbacks. Shared pure logic is in src/posix/browser_common.cpp.

list(APPEND VC_UNIX_SOURCES src/posix/browser_common.cpp)

if(APPLE)
    enable_language(OBJCXX)
    list(APPEND VC_UNIX_SOURCES src/mac/browser_mac.mm)
    # AXUIElement (ApplicationServices), NSWorkspace/NSRunningApplication (AppKit), CGEvent (CoreGraphics).
    list(APPEND VC_UNIX_LIBS "-framework ApplicationServices" "-framework AppKit" "-framework CoreGraphics"
                             "-framework Foundation")
elseif(UNIX)
    list(APPEND VC_UNIX_SOURCES src/linux/browser_linux.cpp)
    # AT-SPI2 is spoken directly over D-Bus with GDBus (glib-2.0 + gio-2.0). Optional: without the GLib dev packages
    # the browser tools compile as stubs that report accessibility is unavailable (X11 input fallbacks still build).
    set(VC_BROWSER_GIO_FOUND FALSE)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(VC_BROWSER_GIO QUIET IMPORTED_TARGET glib-2.0 gio-2.0)
        if(VC_BROWSER_GIO_FOUND)
            list(APPEND VC_UNIX_DEFS VC_HAVE_GIO)
            if(TARGET PkgConfig::VC_BROWSER_GIO)
                list(APPEND VC_UNIX_LIBS PkgConfig::VC_BROWSER_GIO)
            else()
                if(DEFINED VC_BROWSER_GIO_LIBRARIES)
                    list(APPEND VC_UNIX_LIBS ${VC_BROWSER_GIO_LIBRARIES})
                endif()
                function(_vc_browser_gio_include)
                    if(TARGET vc_unix_platform AND DEFINED VC_BROWSER_GIO_INCLUDE_DIRS)
                        target_include_directories(vc_unix_platform PUBLIC ${VC_BROWSER_GIO_INCLUDE_DIRS})
                    endif()
                endfunction()
                cmake_language(DEFER CALL _vc_browser_gio_include)
            endif()
        endif()
    endif()
    if(NOT VC_BROWSER_GIO_FOUND)
        message(STATUS "GLib/GIO (glib-2.0, gio-2.0) not found: Linux browser tools build without AT-SPI2 support")
    endif()
    # VC_HAVE_X11 / VC_HAVE_XTEST are defined by cmake/modules/tools.cmake; browser_linux.cpp reuses them for clicks
    # and typing fallbacks (and xdotool when XTest is not available).
endif()

# Headless tests for the shared browser logic (cache/resolution, role tables, URL validation, window guard,
# formatting, tool registration parity). Defined late so vc_unix_platform exists; QA's tests_unix.cmake may also
# compile the same file into the shared unix test target.
function(_vc_browser_unix_define_tests)
    if(TARGET vc_unix_platform AND EXISTS "${CMAKE_SOURCE_DIR}/tests/unix/test_browser_common.cpp" AND NOT TARGET vc_browser_unix_tests)
        add_executable(vc_browser_unix_tests tests/test_main.cpp tests/unix/test_browser_common.cpp)
        target_link_libraries(vc_browser_unix_tests PRIVATE vc_unix_platform)
        target_include_directories(vc_browser_unix_tests PRIVATE tests)
        add_test(NAME vc_browser_unix_tests COMMAND vc_browser_unix_tests)
    endif()
endfunction()
cmake_language(DEFER CALL _vc_browser_unix_define_tests)

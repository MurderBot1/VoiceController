# Tools module for macOS/Linux (A11 tools-unix): the full built-in tool set (apps/windows, volume/media, input, lock,
# clipboard/files/web/shell) registered from src/tools/builtin_unix.cpp, replacing builtin_portable.cpp for the app
# that links vc_unix_platform.

list(APPEND VC_UNIX_SOURCES
    src/posix/tools_unix_common.cpp
    src/tools/builtin_unix.cpp
    src/posix/typist_unix.cpp
)

if(APPLE)
    enable_language(OBJCXX)
    list(APPEND VC_UNIX_SOURCES src/mac/tools_mac.mm src/mac/typist_mac.mm)
    list(APPEND VC_UNIX_LIBS "-framework Carbon")  # IsSecureEventInputEnabled
    # CGEventPost / AXIsProcessTrusted live in ApplicationServices (CoreGraphics + ApplicationServices).
    list(APPEND VC_UNIX_LIBS "-framework ApplicationServices")
elseif(UNIX)
    list(APPEND VC_UNIX_SOURCES src/linux/tools_linux.cpp)
    # Native X11 input (XTest) is optional: without the X11 dev packages the tools fall back to xdotool/wtype/ydotool.
    find_package(X11 QUIET)
    if(X11_FOUND)
        list(APPEND VC_UNIX_DEFS VC_HAVE_X11)
        if(TARGET X11::X11)
            list(APPEND VC_UNIX_LIBS X11::X11)
        else()
            list(APPEND VC_UNIX_LIBS ${X11_LIBRARIES})
        endif()
        if(X11_XTest_FOUND)
            list(APPEND VC_UNIX_DEFS VC_HAVE_XTEST)
            if(TARGET X11::Xtst)
                list(APPEND VC_UNIX_LIBS X11::Xtst)
            else()
                list(APPEND VC_UNIX_LIBS ${X11_XTest_LIB})
            endif()
        endif()
    endif()
endif()

# Headless tests for the tools-unix pure logic (argv building, output parsing, backend detection). Defined late
# (after vc_unix_platform exists in the top-level CMakeLists). QA's tests_unix.cmake may also compile the same file
# into the shared unix test target; this standalone target keeps the tests running in CI even without that module.
function(_vc_tools_unix_define_tests)
    if(TARGET vc_unix_platform AND EXISTS "${CMAKE_SOURCE_DIR}/tests/unix/test_tools_unix.cpp" AND NOT TARGET vc_tools_unix_tests)
        add_executable(vc_tools_unix_tests tests/test_main.cpp tests/unix/test_tools_unix.cpp)
        target_link_libraries(vc_tools_unix_tests PRIVATE vc_unix_platform)
        target_include_directories(vc_tools_unix_tests PRIVATE tests)
        add_test(NAME vc_tools_unix_tests COMMAND vc_tools_unix_tests)
    endif()
endfunction()
cmake_language(DEFER CALL _vc_tools_unix_define_tests)

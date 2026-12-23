# File tools for macOS/Linux: the same file_manage.cpp, unpacker (libarchive) and zip writer (miniz) as Windows, with the
# OS's own trash, default-app and clipboard services.
include(${CMAKE_SOURCE_DIR}/cmake/miniz.cmake)
include(${CMAKE_SOURCE_DIR}/cmake/libarchive.cmake)

list(APPEND VC_UNIX_SOURCES
    src/tools/file_manage.cpp
    src/tools/file_ops_common.cpp
    src/tools/archive.cpp
    src/tools/zip_archive.cpp
    src/posix/file_ops_posix.cpp)
list(APPEND VC_UNIX_LIBS vc_libarchive vc_miniz)

if(APPLE)
    enable_language(OBJCXX)
    list(APPEND VC_UNIX_SOURCES src/mac/files_mac.mm)
    list(APPEND VC_UNIX_LIBS "-framework AppKit" "-framework Foundation")
elseif(UNIX)
    list(APPEND VC_UNIX_SOURCES src/linux/files_linux.cpp)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(VC_FILES_GIO REQUIRED IMPORTED_TARGET gio-2.0 gio-unix-2.0)
    list(APPEND VC_UNIX_LIBS PkgConfig::VC_FILES_GIO)  # X11 is added by tools.cmake
endif()

function(_vc_files_unix_define_tests)
    if(TARGET vc_unix_platform AND NOT TARGET vc_files_unix_tests)
        add_executable(vc_files_unix_tests tests/test_main.cpp tests/test_archive.cpp tests/unix/test_files_unix.cpp)
        target_link_libraries(vc_files_unix_tests PRIVATE vc_unix_platform)
        target_include_directories(vc_files_unix_tests PRIVATE tests)
        add_test(NAME vc_files_unix_tests COMMAND vc_files_unix_tests)
        set_tests_properties(vc_files_unix_tests PROPERTIES TIMEOUT 300)
    endif()
endfunction()
cmake_language(DEFER CALL _vc_files_unix_define_tests)

# Updater, installer and single-instance support for macOS/Linux (A14 updater-unix).
# Windows keeps src/update/updater.cpp and src/install/installer.cpp; the pure release-asset selection lives in
# src/platform/update_assets.cpp, which is part of vc_portable_core on every OS.
if(NOT WIN32)
    list(APPEND VC_UNIX_SOURCES
        src/posix/self_update_unix.cpp
        src/posix/installer_unix.cpp
        src/posix/single_instance_unix.cpp)

    # Headless tests for autostart files, staging/rollback, checksum verification and the single-instance lock.
    # Defined late (after vc_unix_platform exists in the top-level CMakeLists), like the other unix modules.
    function(_vc_updater_unix_define_tests)
        if(TARGET vc_unix_platform AND EXISTS "${CMAKE_SOURCE_DIR}/tests/unix/test_installer_unix.cpp"
           AND NOT TARGET vc_updater_unix_tests)
            add_executable(vc_updater_unix_tests tests/test_main.cpp tests/unix/test_installer_unix.cpp)
            target_link_libraries(vc_updater_unix_tests PRIVATE vc_unix_platform)
            target_include_directories(vc_updater_unix_tests PRIVATE tests)
            add_test(NAME vc_updater_unix_tests COMMAND vc_updater_unix_tests)
        endif()
    endfunction()
    cmake_language(DEFER CALL _vc_updater_unix_define_tests)
endif()

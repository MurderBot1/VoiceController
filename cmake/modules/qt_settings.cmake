# Qt Settings window (A10 qt-settings): general / skills / conversations pages + push-to-talk binding capture.
# Included from the top-level module glob (non-Windows only). A09's qt.cmake (alphabetically earlier) defines the
# `voicecontroller` executable and finds Qt 6; this module self-registers its sources into that target and adds its own
# offscreen test executable, so it stays harmless if Qt or A09's files are not present yet.
if(UNIX AND EXISTS "${CMAKE_SOURCE_DIR}/src/qt/settings_window.cpp")
    find_package(Qt6 QUIET COMPONENTS Widgets)

    set(VC_QT_SETTINGS_SOURCES
        src/qt/settings_window.cpp
        src/qt/settings_window.h
        src/qt/binding_capture.cpp
        src/qt/binding_capture.h
        src/qt/pages/general_page.cpp
        src/qt/pages/general_page.h
        src/qt/pages/skills_page.cpp
        src/qt/pages/skills_page.h
        src/qt/pages/conversations_page.cpp
        src/qt/pages/conversations_page.h
        src/qt/pages/page_style.h
    )

    function(_vc_qt_settings_define_targets)
        set(sources ${ARGN})
        if(NOT TARGET Qt6::Widgets)
            return()
        endif()

        # Add the Settings window to A09's app target (defined by qt.cmake), unless qt.cmake already listed these
        # sources (it does when settings_window.cpp is present, so voicecontroller_offscreen_tests gets them too).
        if(TARGET voicecontroller AND NOT _vc_qt_settings_in_qt)
            target_sources(voicecontroller PRIVATE ${sources})
        endif()

        # Dedicated offscreen tests (headless: QT_QPA_PLATFORM=offscreen). Uses a test-local stub for vc::qt::theme()
        # and vc::qt::set_mode() so it does not depend on A09's theme.cpp being linked.
        if(TARGET vc_unix_platform AND EXISTS "${CMAKE_SOURCE_DIR}/tests/unix/test_qt_settings.cpp"
           AND EXISTS "${CMAKE_SOURCE_DIR}/src/qt/theme.h"
           AND NOT TARGET vc_qt_settings_tests)
            add_executable(vc_qt_settings_tests
                tests/unix/test_qt_settings_main.cpp
                tests/unix/test_qt_settings.cpp
                ${sources}
            )
            target_link_libraries(vc_qt_settings_tests PRIVATE vc_unix_platform Qt6::Widgets)
            target_include_directories(vc_qt_settings_tests PRIVATE tests src)
            target_compile_definitions(vc_qt_settings_tests PRIVATE VC_QT_SETTINGS_TEST_STUB_THEME)
            set_target_properties(vc_qt_settings_tests PROPERTIES AUTOMOC ON)
            add_test(NAME vc_qt_settings_tests COMMAND vc_qt_settings_tests)
            set_tests_properties(vc_qt_settings_tests PROPERTIES
                ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
                TIMEOUT 120
            )
        endif()
    endfunction()

    cmake_language(DEFER CALL _vc_qt_settings_define_targets "${VC_QT_SETTINGS_SOURCES}")
endif()

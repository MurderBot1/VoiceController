# Qt 6 desktop app for macOS/Linux (A09 qt-shell).
#
# Defines the `voicecontroller` executable (at build/voicecontroller) and the offscreen test target
# `voicecontroller_offscreen_tests`. Included automatically on non-Windows by CMakeLists.txt, after
# cmake/modules/packaging.cmake (alphabetical order), so the install rules that packaging.cmake would have
# emitted are repeated here once the target exists.
#
# Qt is searched QUIET on purpose: portable.yml configures Unix builds on runners without Qt and expects the
# default build to stay green. Without Qt the app target is skipped with a warning (set -DVC_BUILD_QT=OFF to
# silence it). With Qt installed (unix-app.yml: qt6-base-dev on Ubuntu 22.04 = Qt 6.2.4, Homebrew qt@6 on macOS)
# the app builds.

if(DEFINED VC_BUILD_QT AND NOT VC_BUILD_QT)
    return()
endif()

find_package(Qt6 QUIET COMPONENTS Widgets Network)
if(NOT (TARGET Qt6::Widgets AND TARGET Qt6::Network))
    message(WARNING
        "Qt 6 (Widgets, Network) not found: the Qt desktop app target 'voicecontroller' will not be built. "
        "Install Qt 6 development packages (Linux: qt6-base-dev, macOS: brew install qt@6) or pass -DVC_BUILD_QT=OFF.")
    return()
endif()

# Optional A14 (updater-unix) sources: they may not be merged yet, so feature-test at configure time.
set(_vc_qt_defs "")
if(EXISTS "${CMAKE_SOURCE_DIR}/src/posix/self_update_unix.cpp")
    list(APPEND _vc_qt_defs VC_HAVE_UNIX_UPDATER)
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/src/posix/single_instance_unix.cpp")
    list(APPEND _vc_qt_defs VC_HAVE_SINGLE_INSTANCE)
endif()

# A10 owns src/qt/settings_window.cpp; until it lands compile the stub with the same header. Once it is present, also
# compile A10's binding capture + Settings pages in both the app and the offscreen test target (settings_window.cpp
# calls into them). qt_settings.cmake adds the same list to the app target and keeps vc_qt_settings_tests separate.
set(_vc_qt_settings_in_qt OFF)
set(_vc_qt_settings_sources src/qt/settings_window.h src/qt/settings_window_stub.cpp)
if(EXISTS "${CMAKE_SOURCE_DIR}/src/qt/settings_window.cpp")
    set(_vc_qt_settings_in_qt ON)
    set(_vc_qt_settings_sources
        src/qt/settings_window.h src/qt/settings_window.cpp
        src/qt/binding_capture.h src/qt/binding_capture.cpp
        src/qt/pages/page_style.h
        src/qt/pages/general_page.h src/qt/pages/general_page.cpp
        src/qt/pages/skills_page.h src/qt/pages/skills_page.cpp
        src/qt/pages/conversations_page.h src/qt/pages/conversations_page.cpp)
endif()

set(_vc_qt_sources
    src/qt/main_qt.cpp
    src/qt/capture_ui.cpp src/qt/capture_ui.h
    src/qt/qt_frontend.cpp src/qt/qt_frontend.h
    src/qt/hud_overlay.cpp src/qt/hud_overlay.h
    src/qt/tray.cpp src/qt/tray.h
    src/qt/confirm_dialog.cpp src/qt/confirm_dialog.h
    src/qt/setup_dialog.cpp src/qt/setup_dialog.h
    src/qt/theme.cpp src/qt/theme.h
    src/qt/teach_window.cpp src/qt/teach_window.h
    ${_vc_qt_settings_sources})

set(_vc_qt_extra_libs "")
if(APPLE)
    if(NOT CMAKE_OBJCXX_COMPILER_LOADED)
        enable_language(OBJCXX)
    endif()
    set(CMAKE_OBJCXX_STANDARD 20)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
    set(CMAKE_OBJCXX_EXTENSIONS OFF)
    list(APPEND _vc_qt_sources src/mac/hud_mac.mm)
    list(APPEND _vc_qt_extra_libs "-framework AppKit")
elseif(UNIX)
    # Optional Wayland layer-shell integration for the HUD (compiled with VC_HAVE_LAYER_SHELL when available).
    find_package(LayerShellQt QUIET)
    if(TARGET LayerShellQt::Interface)
        list(APPEND _vc_qt_defs VC_HAVE_LAYER_SHELL)
        list(APPEND _vc_qt_extra_libs LayerShellQt::Interface)
    endif()
endif()

add_executable(voicecontroller ${_vc_qt_sources})
set_target_properties(voicecontroller PROPERTIES AUTOMOC ON)
target_compile_definitions(voicecontroller PRIVATE ${_vc_qt_defs})

file(GLOB _vc_qt_test_sources CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/tests/unix/test_qt_*.cpp")
# test_qt_settings.cpp (+ its dedicated main test_qt_settings_main.cpp) builds as its own target
# (vc_qt_settings_tests in qt_settings.cmake) together with A10's pages.
list(FILTER _vc_qt_test_sources EXCLUDE REGEX "test_qt_settings(_main)?\\.cpp$")
if(_vc_qt_test_sources)
    set(_vc_qt_test_support
        src/qt/qt_frontend.cpp src/qt/qt_frontend.h
        src/qt/hud_overlay.cpp src/qt/hud_overlay.h
        src/qt/tray.cpp src/qt/tray.h
        src/qt/confirm_dialog.cpp src/qt/confirm_dialog.h
        src/qt/setup_dialog.cpp src/qt/setup_dialog.h
        src/qt/theme.cpp src/qt/theme.h
        ${_vc_qt_settings_sources}
        ${_vc_qt_test_sources})
    if(APPLE)
        list(APPEND _vc_qt_test_support src/mac/hud_mac.mm)
    endif()
    add_executable(voicecontroller_offscreen_tests ${_vc_qt_test_support})
    set_target_properties(voicecontroller_offscreen_tests PROPERTIES AUTOMOC ON)
    target_compile_definitions(voicecontroller_offscreen_tests PRIVATE ${_vc_qt_defs})
endif()

# vc_unix_platform is created later in the top-level CMakeLists (after all modules are included), so the links,
# include dirs, ctest entry and install rules are deferred to the end of the directory scope.
function(_vc_qt_configure_targets)
    if(TARGET voicecontroller)
        target_include_directories(voicecontroller PRIVATE
            "${CMAKE_SOURCE_DIR}/src" "${CMAKE_BINARY_DIR}/generated")
        if(TARGET vc_unix_platform)
            target_link_libraries(voicecontroller PRIVATE vc_unix_platform)
        endif()
        target_link_libraries(voicecontroller PRIVATE Qt6::Widgets Qt6::Network ${_vc_qt_extra_libs})

        # Mirrors cmake/modules/packaging.cmake (which ran before this target existed).
        set(_vc_pack_dir "${CMAKE_SOURCE_DIR}/packaging")
        if(APPLE)
            install(TARGETS voicecontroller RUNTIME DESTINATION .)
        else()
            install(TARGETS voicecontroller RUNTIME DESTINATION bin)
            if(EXISTS "${_vc_pack_dir}/linux/VoiceController.desktop")
                install(FILES "${_vc_pack_dir}/linux/VoiceController.desktop"
                        DESTINATION share/applications RENAME voicecontroller.desktop)
            endif()
            if(EXISTS "${_vc_pack_dir}/linux/99-voicecontroller.rules")
                install(FILES "${_vc_pack_dir}/linux/99-voicecontroller.rules"
                        DESTINATION share/voicecontroller)
            endif()
            foreach(_size 16 32 48 64 128 256 512)
                if(EXISTS "${_vc_pack_dir}/icons/voicecontroller-${_size}.png")
                    install(FILES "${_vc_pack_dir}/icons/voicecontroller-${_size}.png"
                            DESTINATION share/icons/hicolor/${_size}x${_size}/apps RENAME voicecontroller.png)
                endif()
            endforeach()
        endif()
    endif()

    if(TARGET voicecontroller_offscreen_tests)
        target_include_directories(voicecontroller_offscreen_tests PRIVATE
            "${CMAKE_SOURCE_DIR}/tests" "${CMAKE_SOURCE_DIR}/src" "${CMAKE_BINARY_DIR}/generated")
        if(TARGET vc_unix_platform)
            target_link_libraries(voicecontroller_offscreen_tests PRIVATE vc_unix_platform)
        endif()
        target_link_libraries(voicecontroller_offscreen_tests PRIVATE Qt6::Widgets Qt6::Network ${_vc_qt_extra_libs})
        add_test(NAME voicecontroller_offscreen_tests COMMAND voicecontroller_offscreen_tests)
        set_tests_properties(voicecontroller_offscreen_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
endfunction()
cmake_language(DEFER CALL _vc_qt_configure_targets)

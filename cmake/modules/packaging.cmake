# Packaging helpers for macOS and Linux (auto-included on non-Windows by CMakeLists.txt).
#
# Contract with cmake/modules/qt.cmake (A09):
#   - The Qt desktop app is target `voicecontroller`, with its executable at build/voicecontroller on unix.
#   - qt.cmake is responsible for `find_package(Qt6 ...)` and defining the target; it may check
#     VC_BUILD_QT (defined here, default ON) to allow building without Qt.
#   - Packaging scripts (packaging/macos/make_app.sh, packaging/linux/make_appimage.sh) consume that binary and
#     the version passed via -DVC_VERSION=<version>; packaging.cmake plumbs the version and provides install rules.

option(VC_BUILD_QT "Build the Qt 6 desktop app (voicecontroller) when cmake/modules/qt.cmake is present" ON)

set(VC_PACKAGING_DIR "${CMAKE_SOURCE_DIR}/packaging")
set(VC_PACKAGING_VERSION "${PROJECT_VERSION}")
if(VC_PACKAGING_VERSION STREQUAL "")
    set(VC_PACKAGING_VERSION "${VC_VERSION}")
endif()
set(VC_APP_TARGET "")
if(TARGET voicecontroller)
    set(VC_APP_TARGET "voicecontroller")
endif()

# Install rules so `cmake --install build --prefix <stagedir>` produces a usable layout without the CI scripts:
#   Linux: <prefix>/bin/voicecontroller, desktop file, icons, udev rule (Qt libs still need linuxdeploy for AppImage).
#   macOS: <prefix>/voicecontroller (wrapped into VoiceController.app by packaging/macos/make_app.sh).
if(VC_APP_TARGET)
    if(APPLE)
        install(TARGETS voicecontroller RUNTIME DESTINATION .)
    else()
        install(TARGETS voicecontroller RUNTIME DESTINATION bin)
        install(FILES "${VC_PACKAGING_DIR}/linux/VoiceController.desktop"
                DESTINATION share/applications RENAME voicecontroller.desktop)
        install(FILES "${VC_PACKAGING_DIR}/linux/99-voicecontroller.rules"
                DESTINATION share/voicecontroller)
        foreach(_size 16 32 48 64 128 256 512)
            install(FILES "${VC_PACKAGING_DIR}/icons/voicecontroller-${_size}.png"
                    DESTINATION share/icons/hicolor/${_size}x${_size}/apps RENAME voicecontroller.png)
        endforeach()
    endif()
endif()
if(TARGET voicecontroller_cli)
    install(TARGETS voicecontroller_cli RUNTIME DESTINATION bin)
endif()

message(STATUS "VoiceController packaging: version ${VC_PACKAGING_VERSION}, Qt app target: '${VC_APP_TARGET}' (VC_BUILD_QT=${VC_BUILD_QT})")

// Temporary stub for A10's Settings window (src/qt/settings_window.cpp replaces this file once A10 lands; qt.cmake
// picks A10's file when it exists and compiles this stub otherwise).
#include "qt/settings_window.h"

#include "util.h"

namespace vc::qt {

void SettingsWindow::show(bool first_run) {
    log("qt: Settings window is not available in this build (first_run=%d); A10 qt-settings supplies it", first_run ? 1 : 0);
}

void SettingsWindow::close_if_open() {}

}  // namespace vc::qt

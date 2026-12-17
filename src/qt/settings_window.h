#pragma once
// Settings window contract (A10 qt-settings owns the implementation in src/qt/settings_window.cpp).
// Until A10 lands, settings_window_stub.cpp provides these two entry points; qt.cmake compiles A10's file instead
// as soon as it exists.
namespace vc::qt {

class SettingsWindow {
public:
    static void show(bool first_run);
    static void close_if_open();
};

}  // namespace vc::qt

// Test runner for the Qt offscreen tests (tests/unix/test_qt_*.cpp). Unlike tests/test_main.cpp it creates a
// QApplication first (QT_QPA_PLATFORM=offscreen) because the Qt widgets/dialogs/timers need a GUI application object.
#include <QApplication>
#include <QByteArray>
#include <cstdio>

#include "test.h"

int main(int argc, char** argv) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    for (auto& c : vctest::cases()) {
        std::printf("[ RUN ] %s\n", c.name);
        std::fflush(stdout);
        c.fn();
    }
    std::printf(vctest::failures() ? "%d check(s) FAILED\n" : "all tests passed\n", vctest::failures());
    std::fflush(stdout);
    return vctest::failures() ? 1 : 0;
}

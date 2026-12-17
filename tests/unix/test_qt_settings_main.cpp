// Test runner for the Qt Settings offscreen tests (tests/unix/test_qt_settings.cpp). Creates QApplication on the
// stack in main (like tests/unix/test_qt_main.cpp), so it is destroyed before static destructors at exit.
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

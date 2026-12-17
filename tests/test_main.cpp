#include "test.h"

int main() {
    for (auto& c : vctest::cases()) {
        std::printf("[ RUN ] %s\n", c.name);
        std::fflush(stdout);  // keep output visible in CI even if a test hangs and the process is killed
        c.fn();
    }
    std::printf(vctest::failures() ? "%d check(s) FAILED\n" : "all tests passed\n", vctest::failures());
    std::fflush(stdout);
    return vctest::failures() ? 1 : 0;
}

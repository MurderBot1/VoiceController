#include "test.h"

int main() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);  // keep output visible in CI even if a test hangs and is killed
    for (auto& c : vctest::cases()) {
        std::printf("[ RUN ] %s\n", c.name);
        std::fflush(stdout);
        c.fn();
    }
    std::printf(vctest::failures() ? "%d check(s) FAILED\n" : "all tests passed\n", vctest::failures());
    return vctest::failures() ? 1 : 0;
}

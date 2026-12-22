#include <cstring>

#include "test.h"

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--fake-mcp") == 0 && vctest::fake_server()) return vctest::fake_server()(argv[2]);
    for (auto& c : vctest::cases()) {
        std::printf("[ RUN ] %s\n", c.name);
        std::fflush(stdout);  // keep output visible in CI even if a test hangs and the process is killed
        c.fn();
    }
    std::printf(vctest::failures() ? "%d check(s) FAILED\n" : "all tests passed\n", vctest::failures());
    std::fflush(stdout);
    return vctest::failures() ? 1 : 0;
}

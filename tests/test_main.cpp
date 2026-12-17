// Minimal dependency-free test runner.
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "util.h"

namespace {
struct Case { const char* name; std::function<void()> fn; };
std::vector<Case>& cases() { static std::vector<Case> c; return c; }
int g_fail = 0;
struct Reg { Reg(const char* n, std::function<void()> f) { cases().push_back({n, std::move(f)}); } };
}  // namespace

#define TEST(name) static void name(); static Reg reg_##name(#name, name); static void name()
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_fail; } } while (0)

TEST(version_compare) {
    CHECK(vc::compare_versions("0.1.2", "0.1.10") < 0);
    CHECK(vc::compare_versions("v1.0.0", "1.0.0") == 0);
    CHECK(vc::compare_versions("2.0.0", "1.9.9") > 0);
}

TEST(url_encode) { CHECK(vc::url_encode("a b&c") == "a%20b%26c"); }

int main() {
    for (auto& c : cases()) {
        std::printf("[ RUN ] %s\n", c.name);
        c.fn();
    }
    std::printf(g_fail ? "%d check(s) FAILED\n" : "all tests passed\n", g_fail);
    return g_fail ? 1 : 0;
}

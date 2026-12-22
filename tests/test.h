#pragma once
// Minimal dependency-free test framework.
#include <cstdio>
#include <functional>
#include <vector>

namespace vctest {
struct Case { const char* name; std::function<void()> fn; };
inline std::vector<Case>& cases() { static std::vector<Case> c; return c; }
inline int& failures() { static int f = 0; return f; }
// Set by a test file that needs this binary to act as a helper process (see test_mcp.cpp).
inline int (*&fake_server())(const char*) { static int (*f)(const char*) = nullptr; return f; }
struct Reg { Reg(const char* n, std::function<void()> f) { cases().push_back({n, std::move(f)}); } };
}  // namespace vctest

#define TEST(name) static void name(); static vctest::Reg reg_##name(#name, name); static void name()
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++vctest::failures(); } } while (0)

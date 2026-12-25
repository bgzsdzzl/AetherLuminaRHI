// Copyright (c) 2026 bgzsdzzl
// Minimal self-contained test harness.
#pragma once

#include <cstdio>
#include <cstdlib>

namespace rhi_test {

inline int failures = 0;
inline int checks = 0;

inline void check(bool condition, const char* expression, const char* file, int line) {
    ++checks;
    if (condition) return;
    ++failures;
    std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expression);
}

#define CHECK(expr) ::rhi_test::check(static_cast<bool>(expr), #expr, __FILE__, __LINE__)

inline int finish(const char* name) {
    std::printf("[%s] %d checks, %d failures\n", name, checks, failures);
    return failures == 0 ? 0 : 1;
}

}  // namespace rhi_test


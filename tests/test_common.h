// Copyright (c) 2026 bgzsdzzl
// Minimal self-contained test harness.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rhi_test {

inline int failures = 0;
inline int checks = 0;

inline void check(bool condition, const char* expression, const char* file, int line) {
    ++checks;
    if (condition) return;
    ++failures;
    std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expression);
}

inline bool strictMode() noexcept {
#if defined(_MSC_VER)
    char* value = nullptr;
    size_t length = 0;
    _dupenv_s(&value, &length, "RHI_CI_STRICT");
    const bool strict = value != nullptr && std::strcmp(value, "1") == 0;
    std::free(value);
    return strict;
#else
    const char* value = std::getenv("RHI_CI_STRICT");
    return value != nullptr && std::strcmp(value, "1") == 0;
#endif
}

inline void checkNotSkipped(const char* what, const char* file, int line) {
    if (strictMode()) check(false, what, file, line);
}

#define CHECK(expr) ::rhi_test::check(static_cast<bool>(expr), #expr, __FILE__, __LINE__)
#define STRICT_SKIP(what) ::rhi_test::checkNotSkipped((what), __FILE__, __LINE__)

inline int finish(const char* name) {
    std::printf("[%s] %d checks, %d failures\n", name, checks, failures);
    return failures == 0 ? 0 : 1;
}

}  // namespace rhi_test


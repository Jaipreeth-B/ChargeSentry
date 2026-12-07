// check.hpp - minimal test macros (no framework needed on QNX either).
#pragma once
#include <cstdio>
#include <cstdlib>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                        \
    } while (0)

#define TEST(name) static void name()
#define RUN(name)                          \
    do {                                   \
        std::printf("- %s\n", #name);      \
        name();                            \
    } while (0)

inline int finish() {
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

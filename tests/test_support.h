#pragma once

#include <cstdio>
#include <cstdlib>
#include <string>

namespace pmnfo::test {

inline void report_failure(const char* expression, const char* file, int line) {
    std::fprintf(stderr, "FAIL: %s at %s:%d\n", expression, file, line);
    std::exit(1);
}

} // namespace pmnfo::test

#define TEST_ASSERT(cond)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            ::pmnfo::test::report_failure(#cond, __FILE__, __LINE__);                              \
        }                                                                                          \
    } while (0)

#define TEST_ASSERT_EQ(lhs, rhs) TEST_ASSERT((lhs) == (rhs))

#define TEST_ASSERT_NE(lhs, rhs) TEST_ASSERT((lhs) != (rhs))

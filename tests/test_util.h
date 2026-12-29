/* SPDX-License-Identifier: MPL-2.0 */
/* Shared assertion helpers for Tactus C test executables. */
#ifndef TACTUS_TEST_UTIL_H
#define TACTUS_TEST_UTIL_H

#include <stdio.h>
#include <string.h>

#ifndef ARRAY_LEN
#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#endif

/*
 * TEST_FAIL receives fprintf-style arguments. The default stops the current
 * test function; counter-based tests may define TEST_FAIL before including
 * this header to accumulate failures instead.
 */
#ifndef TEST_FAIL
#define TEST_FAIL(...)                                                       \
    do {                                                                     \
        fprintf(stderr, __VA_ARGS__);                                        \
        return 1;                                                            \
    } while (0)
#endif

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            TEST_FAIL("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                    \
    } while (0)

#define CHECK_EQ(actual, expected)                                           \
    do {                                                                     \
        const long long _a = (long long)(actual);                            \
        const long long _e = (long long)(expected);                          \
        if (_a != _e) {                                                      \
            TEST_FAIL(                                                       \
                "FAIL %s:%d: %s == %lld, expected %s == %lld\n",             \
                __FILE__, __LINE__, #actual, _a, #expected, _e);             \
        }                                                                    \
    } while (0)

#define CHECK_U64(actual, expected)                                          \
    do {                                                                     \
        const unsigned long long _a = (unsigned long long)(actual);          \
        const unsigned long long _e = (unsigned long long)(expected);        \
        if (_a != _e) {                                                      \
            TEST_FAIL(                                                       \
                "FAIL %s:%d: %s == %llu, expected %s == %llu\n",             \
                __FILE__, __LINE__, #actual, _a, #expected, _e);             \
        }                                                                    \
    } while (0)

#endif /* TACTUS_TEST_UTIL_H */

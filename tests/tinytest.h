/*
 * tinytest.h -- Minimal header-only test helpers. One test file = one executable.
 * Usage: CHECK / CHECK_EQ in main(), then "return tt_finish("test_name");".
 * The exit code is the number of failed checks (capped at 255); success prints "<name>: OK".
 */

#ifndef TINYTEST_H
#define TINYTEST_H

#include <stdio.h>

static int tt_checks = 0;
static int tt_failures = 0;

#define CHECK(cond)                                                                    \
    do                                                                                 \
    {                                                                                  \
        tt_checks++;                                                                   \
        if (!(cond))                                                                   \
        {                                                                              \
            tt_failures++;                                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                     \
        }                                                                              \
    } while (0)

#define CHECK_EQ(actual, expected)                                                     \
    do                                                                                 \
    {                                                                                  \
        long long tt_a = (long long)(actual);                                          \
        long long tt_e = (long long)(expected);                                        \
        tt_checks++;                                                                   \
        if (tt_a != tt_e)                                                              \
        {                                                                              \
            tt_failures++;                                                             \
            printf("FAIL %s:%d: %s == %s (actual %lld, expected %lld)\n", __FILE__,    \
                   __LINE__, #actual, #expected, tt_a, tt_e);                          \
        }                                                                              \
    } while (0)

static __inline int tt_finish(const char *name)
{
    if (tt_failures == 0)
    {
        printf("%s: OK (%d checks)\n", name, tt_checks);
        return 0;
    }
    printf("%s: FAILED (%d of %d checks)\n", name, tt_failures, tt_checks);
    return tt_failures > 255 ? 255 : tt_failures;
}

#endif /* TINYTEST_H */

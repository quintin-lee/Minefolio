#ifndef MINEFOLIO_CMOCKA_COMPAT_H
#define MINEFOLIO_CMOCKA_COMPAT_H

/* cmocka documents that these headers precede cmocka.h. */
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <cmocka.h>

/*
 * Named assertions used by Minefolio unit tests. cmocka prints the failing
 * test name, file and line, then unwinds only the current test so the rest of
 * the group keeps running — unlike <assert.h>, which aborts the whole binary.
 */
#define CHECK(cond) assert_true(cond)
#define CHECK_TRUE(cond) assert_true(cond)
#define CHECK_FALSE(cond) assert_false(cond)
#define CHECK_INT_EQUALS(expected, actual) assert_int_equal((expected), (actual))
#define CHECK_INT_NOT_EQUAL(expected, actual) assert_int_not_equal((expected), (actual))
#define CHECK_NULL(ptr) assert_null(ptr)
#define CHECK_NOT_NULL(ptr) assert_non_null(ptr)
#define CHECK_STRING_EQUAL(expected, actual) assert_string_equal((expected), (actual))

#define MF_CMOCKA_TEST(fn) cmocka_unit_test(fn)
#define MF_CMOCKA_RUN(tests) cmocka_run_group_tests(tests, NULL, NULL)

#endif /* MINEFOLIO_CMOCKA_COMPAT_H */

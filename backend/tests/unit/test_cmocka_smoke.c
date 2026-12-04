#include "cmocka_compat.h"

/* Verifies the named assertion wrappers and that all group cases are run. */
static void test_named_assertions(void **state)
{
    (void)state;
    const int    a = 2;
    const char*  s = "cmocka";

    CHECK(a == 2);
    CHECK_TRUE(a > 0);
    CHECK_FALSE(a < 0);
    CHECK_INT_EQUALS(2, a);
    CHECK_INT_NOT_EQUAL(3, a);
    CHECK_NOT_NULL(s);
    CHECK_STRING_EQUAL("cmocka", s);
}

static void test_second_case_still_runs(void **state)
{
    (void)state;
    CHECK_INT_EQUALS(42, 40 + 2);
}

int
main(void)
{
    const struct CMUnitTest tests[] = {
        MF_CMOCKA_TEST(test_named_assertions),
        MF_CMOCKA_TEST(test_second_case_still_runs),
    };
    return MF_CMOCKA_RUN(tests);
}

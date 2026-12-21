/**
 * @file test_domain_file.c
 * @brief 文件领域规则单元测试 (domain/file/rules.c)
 */

#include "domain/file/rules.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void
test_validate_supported(void)
{
    /* 支持的扩展名 */
    assert(mf_file_rule_validate_supported("notes.txt") == true);
    assert(mf_file_rule_validate_supported("a/b.log") == true);
    assert(mf_file_rule_validate_supported("readme.md") == true);
    assert(mf_file_rule_validate_supported("data.csv") == true);
    assert(mf_file_rule_validate_supported("data.tsv") == true);
    assert(mf_file_rule_validate_supported("doc.pdf") == true);
    assert(mf_file_rule_validate_supported("pkg.zip") == true);

    /* 不支持/异常输入 */
    assert(mf_file_rule_validate_supported("movie.mp4") == false);
    assert(mf_file_rule_validate_supported("noextension") == false);
    assert(mf_file_rule_validate_supported("") == false);
    assert(mf_file_rule_validate_supported(NULL) == false);
    assert(mf_file_rule_validate_supported("archive.tar") == false);
    assert(mf_file_rule_validate_supported("x.TXT") == false); /* 大小写敏感 */

    printf("PASS: test_validate_supported\n");
}

static void
test_validate_size(void)
{
    assert(mf_file_rule_validate_size(1) == true);
    assert(mf_file_rule_validate_size(10 * 1024 * 1024 - 1) == true);

    assert(mf_file_rule_validate_size(0) == false);
    assert(mf_file_rule_validate_size(10 * 1024 * 1024) == false);
    assert(mf_file_rule_validate_size(100ULL * 1024 * 1024) == false);

    printf("PASS: test_validate_size\n");
}

static void
test_validate_csv_required(void)
{
    assert(mf_file_rule_validate_csv_required("2024-01-01", "CMB", "expense", "10.00") == true);

    assert(mf_file_rule_validate_csv_required("", "CMB", "expense", "10.00") == false);
    assert(mf_file_rule_validate_csv_required("2024-01-01", "", "expense", "10.00") == false);
    assert(mf_file_rule_validate_csv_required("2024-01-01", "CMB", "", "10.00") == false);
    assert(mf_file_rule_validate_csv_required("2024-01-01", "CMB", "expense", "") == false);
    assert(mf_file_rule_validate_csv_required(NULL, "CMB", "expense", "10.00") == false);
    assert(mf_file_rule_validate_csv_required("2024-01-01", NULL, "expense", "10.00") == false);
    assert(mf_file_rule_validate_csv_required("2024-01-01", "CMB", NULL, "10.00") == false);
    assert(mf_file_rule_validate_csv_required("2024-01-01", "CMB", "expense", NULL) == false);

    printf("PASS: test_validate_csv_required\n");
}

int
main(void)
{
    test_validate_supported();
    test_validate_size();
    test_validate_csv_required();
    printf("All domain file tests passed\n");
    return 0;
}

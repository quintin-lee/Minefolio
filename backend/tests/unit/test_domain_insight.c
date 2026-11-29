#include "domain/insight/entity.h"
#include "domain/insight/rules.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void
test_fingerprint_and_severity_validation(void)
{
    assert(mf_insight_validate_fingerprint("budget_pace:total:2026-11") == true);
    assert(mf_insight_validate_fingerprint("holding_conc:asset:42") == true);
    assert(mf_insight_validate_fingerprint("dup_exp:10:12") == true);
    assert(mf_insight_validate_fingerprint("") == false);
    assert(mf_insight_validate_fingerprint("bad space") == false);
    assert(mf_insight_validate_fingerprint("bad;sql") == false);
    assert(mf_insight_validate_fingerprint("../etc/passwd") == false);

    assert(mf_insight_parse_severity("critical") == MF_INSIGHT_SEV_CRITICAL);
    assert(mf_insight_parse_severity("warning") == MF_INSIGHT_SEV_WARNING);
    assert(mf_insight_parse_severity("info") == MF_INSIGHT_SEV_INFO);
    assert(mf_insight_severity_str(MF_INSIGHT_SEV_CRITICAL)[0] == 'c');

    assert(mf_insight_validate_dismiss_days(0) == true);
    assert(mf_insight_validate_dismiss_days(7) == true);
    assert(mf_insight_validate_dismiss_days(90) == true);
    assert(mf_insight_validate_dismiss_days(-1) == false);
    assert(mf_insight_validate_dismiss_days(91) == false);
    printf("PASS: test_fingerprint_and_severity_validation\n");
}

static void
test_budget_and_expense_rules(void)
{
    /* Budget pace: < 1 historical month skipped */
    assert(mf_insight_eval_budget_severity(5000.0, 4000.0, 0.5, 0) == MF_INSIGHT_SEV_NONE);
    /* 84% < 85% and projected 84% < 100% -> none */
    assert(mf_insight_eval_budget_severity(840.0, 1000.0, 0.9, 3) == MF_INSIGHT_SEV_NONE);
    /* 85% -> warning */
    assert(mf_insight_eval_budget_severity(850.0, 1000.0, 0.9, 3) == MF_INSIGHT_SEV_WARNING);
    /* 50% at 30% month progress -> projected 166% -> warning */
    assert(mf_insight_eval_budget_severity(500.0, 1000.0, 0.3, 3) == MF_INSIGHT_SEV_WARNING);
    /* 100% actual -> critical */
    assert(mf_insight_eval_budget_severity(1000.0, 1000.0, 0.5, 3) == MF_INSIGHT_SEV_CRITICAL);

    /* Anomaly expense */
    assert(mf_insight_eval_anomaly_severity(199.0, 50.0, 5) == MF_INSIGHT_SEV_NONE);   /* < 200 */
    assert(mf_insight_eval_anomaly_severity(300.0, 100.0, 2) == MF_INSIGHT_SEV_NONE);  /* samples < 3 */
    assert(mf_insight_eval_anomaly_severity(240.0, 100.0, 5) == MF_INSIGHT_SEV_NONE);  /* 2.4x < 2.5x */
    assert(mf_insight_eval_anomaly_severity(250.0, 100.0, 5) == MF_INSIGHT_SEV_WARNING); /* 2.5x */
    assert(mf_insight_eval_anomaly_severity(400.0, 100.0, 5) == MF_INSIGHT_SEV_CRITICAL);/* 4.0x */

    /* Duplicate expense */
    assert(mf_insight_eval_duplicate_severity(100.0) == MF_INSIGHT_SEV_WARNING);
    assert(mf_insight_eval_duplicate_severity(500.0) == MF_INSIGHT_SEV_CRITICAL);
    printf("PASS: test_budget_and_expense_rules\n");
}

static void
test_holding_and_sorting_top6(void)
{
    /* Single holding 100% must NOT warn concentration */
    assert(mf_insight_eval_concentration_severity(1.0, 1) == MF_INSIGHT_SEV_NONE);
    assert(mf_insight_eval_concentration_severity(0.35, 2) == MF_INSIGHT_SEV_NONE);
    assert(mf_insight_eval_concentration_severity(0.36, 2) == MF_INSIGHT_SEV_WARNING);
    assert(mf_insight_eval_concentration_severity(0.51, 2) == MF_INSIGHT_SEV_CRITICAL);

    /* Drawdown */
    assert(mf_insight_eval_drawdown_severity(-0.149) == MF_INSIGHT_SEV_NONE);
    assert(mf_insight_eval_drawdown_severity(-0.15) == MF_INSIGHT_SEV_WARNING);
    assert(mf_insight_eval_drawdown_severity(-0.25) == MF_INSIGHT_SEV_CRITICAL);

    /* Sorting + Top 6 truncation */
    mf_insight_item_t items[8];
    memset(items, 0, sizeof(items));
    for (int i = 0; i < 8; i++) {
        snprintf(items[i].fingerprint, sizeof(items[i].fingerprint), "item_%d", i);
        items[i].severity = (i == 7) ? MF_INSIGHT_SEV_CRITICAL
                          : (i >= 4) ? MF_INSIGHT_SEV_WARNING
                                     : MF_INSIGHT_SEV_INFO;
        items[i].rule_priority = (i % 3) + 1;
        items[i].deviation_score = (double)i;
    }
    size_t count = mf_insight_sort_and_cap(items, 8, MF_INSIGHT_MAX_RETURNED);
    assert(count == 6);
    assert(strcmp(items[0].fingerprint, "item_7") == 0); /* critical first */
    assert(items[1].severity == MF_INSIGHT_SEV_WARNING);

    /* FNV-1a64 hash determinism regardless of input order */
    const char* a[2] = {"b:2", "a:1"};
    const char* b[2] = {"a:1", "b:2"};
    char        ha[32], hb[32];
    mf_insight_hash_fingerprints(a, 2, ha, sizeof(ha));
    mf_insight_hash_fingerprints(b, 2, hb, sizeof(hb));
    assert(strcmp(ha, hb) == 0);
    assert(strlen(ha) == 16);
    printf("PASS: test_holding_and_sorting_top6\n");
}

int
main(void)
{
    test_fingerprint_and_severity_validation();
    test_budget_and_expense_rules();
    test_holding_and_sorting_top6();
    return 0;
}

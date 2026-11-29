#pragma once

#include "domain/insight/entity.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Validate insight fingerprint format (non-empty, <=96 chars, [a-zA-Z0-9:_-]). */
bool mf_insight_validate_fingerprint(const char* fp);

/** Validate snooze days (0 = permanent, 1..90 = days). */
bool mf_insight_validate_dismiss_days(int days);

/** Parse severity string ("critical"/"warning"/"info") into enum. */
mf_insight_severity_t mf_insight_parse_severity(const char* s);

/** Format severity enum as lowercase string. */
const char* mf_insight_severity_str(mf_insight_severity_t sev);

/** Evaluate monthly budget pace severity against baseline and elapsed month progress. */
mf_insight_severity_t mf_insight_eval_budget_severity(double actual,
                                                      double baseline,
                                                      double month_progress,
                                                      int    hist_months);

/** Evaluate single-expense anomaly severity vs 90-day category average. */
mf_insight_severity_t mf_insight_eval_anomaly_severity(double amount, double avg_90d, int samples);

/** Evaluate duplicate-expense severity based on amount threshold. */
mf_insight_severity_t mf_insight_eval_duplicate_severity(double amount);

/** Evaluate portfolio single-holding concentration severity (skipped when holding_count < 2). */
mf_insight_severity_t mf_insight_eval_concentration_severity(double weight, int holding_count);

/** Evaluate holding drawdown severity from cost basis return rate. */
mf_insight_severity_t mf_insight_eval_drawdown_severity(double return_rate);

/** Sort insights by severity -> rule_priority -> deviation_score -> fingerprint and cap count. */
size_t mf_insight_sort_and_cap(mf_insight_item_t* items, size_t count, size_t max_out);

/** Compute order-independent FNV-1a64 hex hash over insight fingerprints. */
void mf_insight_hash_fingerprints(const char** fps, size_t count, char* out_hex, size_t out_cap);

#ifdef __cplusplus
}
#endif

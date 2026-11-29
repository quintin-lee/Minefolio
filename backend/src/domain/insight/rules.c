#include "domain/insight/rules.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool
mf_insight_validate_fingerprint(const char* fp)
{
    if (!fp || !fp[0]) {
        return false;
    }
    size_t len = strlen(fp);
    if (len == 0 || len > 96) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)fp[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == ':' || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool
mf_insight_validate_dismiss_days(int days)
{
    return days == 0 || (days >= 1 && days <= 90);
}

mf_insight_severity_t
mf_insight_parse_severity(const char* s)
{
    if (!s) {
        return MF_INSIGHT_SEV_NONE;
    }
    if (strcmp(s, "critical") == 0) {
        return MF_INSIGHT_SEV_CRITICAL;
    }
    if (strcmp(s, "warning") == 0) {
        return MF_INSIGHT_SEV_WARNING;
    }
    if (strcmp(s, "info") == 0) {
        return MF_INSIGHT_SEV_INFO;
    }
    return MF_INSIGHT_SEV_NONE;
}

const char*
mf_insight_severity_str(mf_insight_severity_t sev)
{
    switch (sev) {
    case MF_INSIGHT_SEV_CRITICAL:
        return "critical";
    case MF_INSIGHT_SEV_WARNING:
        return "warning";
    case MF_INSIGHT_SEV_INFO:
        return "info";
    default:
        return "none";
    }
}

mf_insight_severity_t
mf_insight_eval_budget_severity(double actual, double baseline, double month_progress, int hist_months)
{
    if (hist_months < 1 || baseline <= 0.0 || actual <= 0.0) {
        return MF_INSIGHT_SEV_NONE;
    }
    double usage = actual / baseline;
    if (usage >= 1.0) {
        return MF_INSIGHT_SEV_CRITICAL;
    }
    if (usage >= 0.85) {
        return MF_INSIGHT_SEV_WARNING;
    }
    if (month_progress >= 0.20) {
        double projected = actual / month_progress;
        if (projected >= baseline) {
            return MF_INSIGHT_SEV_WARNING;
        }
    }
    return MF_INSIGHT_SEV_NONE;
}

mf_insight_severity_t
mf_insight_eval_anomaly_severity(double amount, double avg_90d, int samples)
{
    if (samples < 3 || avg_90d <= 0.0 || amount < 200.0) {
        return MF_INSIGHT_SEV_NONE;
    }
    double ratio = amount / avg_90d;
    if (ratio >= 4.0) {
        return MF_INSIGHT_SEV_CRITICAL;
    }
    if (ratio >= 2.5) {
        return MF_INSIGHT_SEV_WARNING;
    }
    return MF_INSIGHT_SEV_NONE;
}

mf_insight_severity_t
mf_insight_eval_duplicate_severity(double amount)
{
    if (amount <= 0.0) {
        return MF_INSIGHT_SEV_NONE;
    }
    return (amount >= 500.0) ? MF_INSIGHT_SEV_CRITICAL : MF_INSIGHT_SEV_WARNING;
}

mf_insight_severity_t
mf_insight_eval_concentration_severity(double weight, int holding_count)
{
    if (holding_count < 2) {
        return MF_INSIGHT_SEV_NONE;
    }
    if (weight > 0.50) {
        return MF_INSIGHT_SEV_CRITICAL;
    }
    if (weight > 0.35) {
        return MF_INSIGHT_SEV_WARNING;
    }
    return MF_INSIGHT_SEV_NONE;
}

mf_insight_severity_t
mf_insight_eval_drawdown_severity(double return_rate)
{
    if (return_rate <= -0.25) {
        return MF_INSIGHT_SEV_CRITICAL;
    }
    if (return_rate <= -0.15) {
        return MF_INSIGHT_SEV_WARNING;
    }
    return MF_INSIGHT_SEV_NONE;
}

static int
cmp_insight_item(const void* pa, const void* pb)
{
    const mf_insight_item_t* a = (const mf_insight_item_t*)pa;
    const mf_insight_item_t* b = (const mf_insight_item_t*)pb;
    if (a->severity != b->severity) {
        return (b->severity > a->severity) ? 1 : -1;
    }
    if (a->rule_priority != b->rule_priority) {
        return (b->rule_priority > a->rule_priority) ? 1 : -1;
    }
    if (a->deviation_score != b->deviation_score) {
        return (b->deviation_score > a->deviation_score) ? 1 : -1;
    }
    return strcmp(a->fingerprint, b->fingerprint);
}

size_t
mf_insight_sort_and_cap(mf_insight_item_t* items, size_t count, size_t max_out)
{
    if (!items || count == 0 || max_out == 0) {
        return 0;
    }
    qsort(items, count, sizeof(mf_insight_item_t), cmp_insight_item);
    return count < max_out ? count : max_out;
}

static int
cmp_str_ptr(const void* pa, const void* pb)
{
    const char* const* a = (const char* const*)pa;
    const char* const* b = (const char* const*)pb;
    return strcmp(*a ? *a : "", *b ? *b : "");
}

void
mf_insight_hash_fingerprints(const char** fps, size_t count, char* out_hex, size_t out_cap)
{
    if (!out_hex || out_cap == 0) {
        return;
    }
    out_hex[0] = '\0';
    if (!fps || count == 0) {
        snprintf(out_hex, out_cap, "0000000000000000");
        return;
    }

    const char* sorted[MF_INSIGHT_MAX_CANDIDATES];
    size_t      n = count < MF_INSIGHT_MAX_CANDIDATES ? count : MF_INSIGHT_MAX_CANDIDATES;
    for (size_t i = 0; i < n; i++) {
        sorted[i] = fps[i] ? fps[i] : "";
    }
    qsort(sorted, n, sizeof(const char*), cmp_str_ptr);

    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < n; i++) {
        const char* s = sorted[i];
        for (size_t j = 0; s[j] != '\0'; j++) {
            h ^= (uint64_t)(unsigned char)s[j];
            h *= 1099511628211ULL;
        }
        h ^= (uint64_t)'|';
        h *= 1099511628211ULL;
    }
    snprintf(out_hex, out_cap, "%016llx", (unsigned long long)h);
}

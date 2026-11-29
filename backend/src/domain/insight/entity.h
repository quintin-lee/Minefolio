#pragma once

#include <stdbool.h>
#include <stdint.h>

#define MF_INSIGHT_MAX_RETURNED 6
#define MF_INSIGHT_MAX_CANDIDATES 32

typedef enum {
    MF_INSIGHT_SEV_NONE     = 0,
    MF_INSIGHT_SEV_INFO     = 1,
    MF_INSIGHT_SEV_WARNING  = 2,
    MF_INSIGHT_SEV_CRITICAL = 3,
} mf_insight_severity_t;

typedef enum {
    MF_INSIGHT_COPILOT_SEND     = 0,
    MF_INSIGHT_COPILOT_WORKFLOW = 1,
} mf_insight_copilot_mode_t;

typedef struct {
    char                      fingerprint[97];
    char                      rule_code[48];
    mf_insight_severity_t     severity;
    int                       rule_priority;   /* higher = higher priority */
    double                    deviation_score; /* tie-breaker within same severity & rule */
    char                      category[32];    /* budget / spending / portfolio / schedule / hygiene */
    char                      title[128];
    char                      summary[384];
    char                      metric_label[64];
    char                      metric_value[64];
    bool                      is_amount_sensitive;
    char                      action_link[128];
    mf_insight_copilot_mode_t copilot_mode;
    char                      copilot_label[64];
    char                      copilot_prompt[256];
    char                      copilot_workflow_id[64];
    char                      copilot_month[16];
    char                      copilot_page_key[32];
    char                      copilot_entity_type[16];
    int64_t                   copilot_entity_id;
} mf_insight_item_t;

typedef struct {
    int64_t id;
    int64_t user_id;
    int64_t ledger_id;
    char    fingerprint[97];
    char    snooze_until[16];
} mf_insight_dismissal_t;

typedef struct {
    int64_t               user_id;
    int64_t               ledger_id;
    bool                  enabled;
    mf_insight_severity_t min_severity;
    char                  last_push_date[16];
    char                  last_fingerprints_hash[32];
} mf_insight_push_pref_t;

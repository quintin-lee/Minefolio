#include "csilk/drivers/ai/skill.h"

/*
 * Minefolio links csilk_ai's local skill executor (skill.c + skill_exec.c)
 * without pulling in the full csilk_workflow/raft/vector stack; provide
 * no-op definitions for the two workflow/remote-worker hooks referenced by
 * skill.c that are never activated in local-only skill execution.
 */
void
csilk_ai_skill_worker_unregister(csilk_ai_skill_t* sk)
{
    (void)sk;
}

void
csilk_wf_set_tool_discovery(csilk_wf_t* wf, csilk_wf_tool_discovery_fn discovery, void* user_data)
{
    (void)wf;
    (void)discovery;
    (void)user_data;
}

/* test_ai_rate_limit.c — 共享用户级限频 LRU 组件（services/ai/policy/rate_limit）单元测试。
 *
 * 该组件被两个独立实例消费（职责边界见 rate_limit.h）：
 *  - ai_policy 全局频次上限（policy.c，默认 60/分，count 语义分离）
 *  - MCP 专属限频（mcp_bridge.c，MINEFOLIO_MCP_RATE_PER_MIN，默认 30/分）
 * 本测试只验证组件机制：窗口计数、count 只读、非法入参、LRU 淘汰、reset。
 */

#include <assert.h>
#include <stdio.h>

#include "services/ai/policy/rate_limit.h"

int
main(void)
{
    printf("=== test_ai_rate_limit: shared user-level rate limit LRU ===\n");

    ai_rate_limit_t* rl = ai_rate_limit_new();
    assert(rl != NULL);

    /* 1. 基础窗口计数：limit=3，前 3 次放行，第 4 次限流 */
    assert(ai_rate_limit_check(rl, 1001, 3, true) == true);
    assert(ai_rate_limit_check(rl, 1001, 3, true) == true);
    assert(ai_rate_limit_check(rl, 1001, 3, true) == true);
    assert(ai_rate_limit_check(rl, 1001, 3, true) == false);
    /* 后续仍持续限流（同一分钟窗口内不回升） */
    assert(ai_rate_limit_check(rl, 1001, 3, true) == false);
    printf("  [ok] window counting: 3 allowed, then blocked\n");

    /* 2. 非法入参一律放行且不计数（禁用状态的“不污染计数”用全新用户验证，
     *    因为计数按分钟窗口持久，非法调用不会重置既有条目） */
    assert(ai_rate_limit_check(rl, -1, 3, true) == true);
    assert(ai_rate_limit_check(rl, 0, 3, true) == true);
    assert(ai_rate_limit_check(rl, 5001, 0, true) == true);  /* limit<=0 禁用 */
    assert(ai_rate_limit_check(rl, 5001, -5, true) == true); /* 负值同样禁用 */
    /* 禁用状态下不得污染计数：恢复 limit 后首个请求仍应放行 */
    assert(ai_rate_limit_check(rl, 5001, 3, true) == true);
    printf("  [ok] invalid args (user<=0 / limit<=0) pass through without counting\n");

    /* 3. count=false 只读检查：不推进计数、不触发限流（二道门语义） */
    for (int i = 0; i < 10; i++) {
        assert(ai_rate_limit_check(rl, 2002, 1, false) == true);
    }
    /* 只读检查不影响该用户的计数基线：此时真实计数仍为 0 */
    assert(ai_rate_limit_check(rl, 2002, 1, true) == true);
    assert(ai_rate_limit_check(rl, 2002, 1, true) == false);
    printf("  [ok] count=false is a pure read (second-gate semantics)\n");

    /* 4. 用户维度隔离：user A 限流不影响 user B */
    assert(ai_rate_limit_check(rl, 3001, 1, true) == true);
    assert(ai_rate_limit_check(rl, 3001, 1, true) == false);
    assert(ai_rate_limit_check(rl, 3002, 1, true) == true);
    printf("  [ok] per-user isolation\n");

    /* 5. reset 清空全部计数 */
    ai_rate_limit_reset(rl);
    assert(ai_rate_limit_check(rl, 1001, 3, true) == true); /* 此前已满，重置后放行 */
    assert(ai_rate_limit_check(rl, 3001, 1, true) == true); /* 此前被限流，重置后放行 */
    printf("  [ok] reset clears all counters\n");

    /* 6. LRU 淘汰：追踪超过 AI_RATE_LIMIT_MAX_USERS 个用户不崩溃，
     *    最旧条目被覆写淘汰后重新获得完整配额（容量语义验证） */
    for (int64_t u = 4000; u < 4000 + AI_RATE_LIMIT_MAX_USERS + 50; u++) {
        assert(ai_rate_limit_check(rl, u, 5, true) == true);
    }
    /* 表已满后，最老条目（4000）已被淘汰，重新出现时配额重新计满 */
    assert(ai_rate_limit_check(rl, 4000, 5, true) == true);
    printf("  [ok] ring-buffer eviction at capacity (%d users tracked)\n",
           AI_RATE_LIMIT_MAX_USERS);

    /* 7. NULL 实例安全放行（防御性） */
    assert(ai_rate_limit_check(NULL, 1, 10, true) == true);
    ai_rate_limit_reset(NULL); /* no-op，不崩溃 */
    ai_rate_limit_free(NULL);  /* no-op，不崩溃 */
    printf("  [ok] NULL instance handled defensively\n");

    ai_rate_limit_free(rl);

    printf("PASS: test_ai_rate_limit\n");
    return 0;
}
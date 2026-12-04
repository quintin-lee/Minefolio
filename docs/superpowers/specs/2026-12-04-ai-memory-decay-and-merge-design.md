# AI 长期记忆时间衰减与自动合并设计文档

**日期**：2026-12-04  
**状态**：待审阅  
**关联模块**：`backend/src/services/ai/memory/`、`backend/src/application/ai/`、`backend/src/infrastructure/repositories/`、`backend/src/interfaces/http/controllers/`、`frontend/src/components/settings/`

---

## 1. 背景与目标

Minefolio 长期财务记忆（`ai_user_memories`）设置了单用户 100 条活跃记忆与 20 条待审核候选（`MF_AI_MEMORY_MAX_CANDIDATES_PER_USER`）的容量上限。现有实现仅具备：
- 检索打分中对 `fact` 类做粗粒度两档加减分（`updated_at` 距今 ≤14 天 `+8`、>90 天 `-8`），未结合 `last_hit_at` 做连续衰减；
- 新记忆写入/提炼时的单条相似度拦截，缺少**存量记忆**定期聚类合并；
- 仅在用户手动点击「健康检查」时提示 >120 天零命中冷事实，后台维护只自动归档带 `expires_at` 的条目，也不清理长期未审核的 `candidate`，导致时间长了之后冗余与过时记忆占据检索预算、甚至阻塞候选提炼。

**设计目标**：
1. 在检索排序阶段引入基于最近活跃时间与命中热度的**连续时间衰减**，让长期未用记忆平滑降温。
2. 在后台维护与手动整理阶段引入**分层自动衰减归档**（含超时未审核 `candidate` 清理），持续降低噪声并释放配额。
3. 引入**双通道（向量 + 词法）存量相似记忆聚类与分级自动合并**，合并冗余条目并累加命中计数。
4. 保持完全可逆与可观测：自动淘汰/合并的旧条目统一进入 `archived` 并结构化记录原因与合并去向，前端清晰展示且支持一键恢复。

---

## 2. 非目标与反向目标

- **非目标**：
  - 不修改移动端离线 `sql.js` 本地库表结构与 `SyncEngine`（AI 记忆仅运行于在线服务端 API）。
  - 不自动删除（物理 `DELETE`）任何记忆，所有自动淘汰/合并淘汰均采用 `status = 'archived'` 软归档。
- **反向目标（严禁发生）**：
  - **绝不静默覆盖或归档** `pinned = 1`（置顶）、`locked = 1`（锁定）或 `source = 'user'`（手动创建）的记忆正文与生命周期状态。
  - **绝不跨账本（`ledger_id`）或跨绑定实体（`linked_entity_type` / `linked_entity_id`）合并**，防止不同账户/资产的同类规则混淆。
  - **绝不出现 DB 与 Qdrant 状态漂移**：所有归档或合并重写必须在同一数据库事务内同步写入 `ai_memory_sync_outbox`（`delete` / `upsert`）。

---

## 3. 架构方案选择

| 方案 | 做法 | 优点 | 权衡 |
| :--- | :--- | :--- | :--- |
| **方案 A（已选）** | 新增双引擎迁移 `V055__ai_memory_decay_and_merge.sql` 扩展 `archive_reason` 与 `merged_into_id`；新增独立用例 `memory_consolidation_usecases.c` + `POST /api/ai/memories/consolidate` | 与 `stale_reason`（关联实体失效）语义完全解耦，不会互相覆盖；支持结构化展示“已合并至 #ID”，恢复时自动清理标记 | 需要新增一次 SQLite/PostgreSQL 迁移 |
| **方案 B** | 复用 `stale_reason` 拼接存放归档/合并原因 | 零迁移成本 | 与关联实体健康检查冲突，无法结构化追踪 `merged_into_id` |

---

## 4. 数据库迁移（`V055`）

新增双引擎迁移：
- `backend/sql/migrations/sqlite/V055__ai_memory_decay_and_merge.sql`
- `backend/sql/migrations/postgres/V055__ai_memory_decay_and_merge.sql`

在 `ai_user_memories` 新增两列：
- `archive_reason TEXT NOT NULL DEFAULT ''`：枚举约定为 `''`（正常/手动归档）、`'decay_unused'`（衰减自动归档）、`'candidate_expired'`（待审核超时归档）、`'merged_duplicate'`（规则去重合并归档）、`'merged_llm'`（LLM 融合合并归档）。
- `merged_into_id INTEGER NOT NULL DEFAULT 0`（PostgreSQL 为 `BIGINT NOT NULL DEFAULT 0`）：指向保留/融合后的主记忆 ID；非合并归档时为 `0`。

同步更新仓储层：
- `MEMORY_SELECT_COLS`（`ai_memory_repo_internal.h`）补充 `archive_reason, merged_into_id`。
- `ai_memory_lifecycle_repo_impl.c` 新增：
  - `mf_ai_memory_repo_archive_with_meta(pool, user_id, id, archive_reason, merged_into_id)`：在事务内更新 `status = 'archived'`、`archive_reason`、`merged_into_id`、`updated_at`。
  - `mf_ai_memory_repo_clear_archive_meta(pool, user_id, id)`：供 `mf_memory_usecase_restore()` 恢复时清空 `archive_reason` 与 `merged_into_id`。
  - `mf_ai_memory_repo_add_hits(pool, user_id, id, delta_hits)`：合并时把被归档从条目的 `hit_count` 累加到主条目。
  - `mf_ai_memory_repo_list_active_or_cand_users(pool, limit)`：列出存在 `active` 或 `candidate` 记忆的用户 ID 列表供后台巡检。

---

## 5. 连续时间衰减模型

### 5.1 活跃锚点与有效年龄

在 `memory_ranker.c` 新增 `ai_memory_days_since_activity(last_hit_at, updated_at, created_at)`：
- 取三个时间戳中**最新**的合法日期计算距今天数 `raw_days`（每次命中注入都会调用 `mf_ai_memory_repo_record_hits` 更新 `last_hit_at`，实现“使用即保鲜”）。
- 结合 `hit_count` 计算有效年龄（使用频次越高，衰减越慢）：
  $$\text{effective\_age} = \frac{\text{raw\_days}}{1.0 + 0.35 \times \ln(1 + \max(0, \text{hit\_count}))}$$

### 5.2 检索排序连续衰减（`user_memory.c`）

替换原有的 `fact` 硬阶梯（`age <= 14 ? +8 : (age > 90 ? -8 : 0)`），按 `kind` 使用半衰期公式计算时间因子 $d = 0.5^{\text{effective\_age} / H_{\text{kind}}}$：
- `fact`（$H = 30$ 天）：先验加减范围 `[+8, -14]`，即 `round(22.0 * d - 14.0)`（刚创建/命中 `+8`，30 天未动 `-3`，90 天未动 `-11`，趋近 `-14`）。
- `preference`（$H = 60$ 天）：先验加减范围 `[0, -10]`，即 `round(10.0 * d - 10.0)`（避免新建 preference 压过置顶 fact）。
- `rule` / `profile`（$H = 180$ 天）：仅微幅降温，范围 `[0, -4]`，即 `round(4.0 * d - 4.0)`。
- 维持既有约束：`pinned` 条目依然绝对置顶；`is_stale` 仍扣减 `-35`；无 `query` 时若未命中检索过滤则按 `prior_score` 排序。

### 5.3 自动衰减归档规则

仅作用于 **`status = 'active'`、`enabled = 1`、`pinned = 0`、`locked = 0`、`source = 'ai'`** 的条目：
- `fact`：`effective_age > 90.0` 天（或 `raw_days > 90 && hit_count == 0`）→ 归档并写入 `archive_reason = 'decay_unused'`。
- `preference`：`effective_age > 180.0` 天 → 归档并写入 `archive_reason = 'decay_unused'`。
- `rule` / `profile`：**永不因时间衰减自动归档**。

待审核清理（仅作用于 **`status = 'candidate'`、`source = 'ai'`、`pinned = 0`、`locked = 0`**；用户手动导入的 `source = 'user'` 候选不受影响）：
- `raw_days > 30`（按 `updated_at` / `created_at` 计算）→ 归档并写入 `archive_reason = 'candidate_expired'`，防止占满 20 条上限阻塞后续提炼。

### 5.4 执行顺序约束

在 `mf_memory_usecase_consolidate()` 与后台整理任务中，严格按以下顺序执行：
1. 先执行 `mf_ai_memory_repo_archive_expired`（归档 `expires_at < today` 的已到期记忆）；
2. 再执行第 5.3 节的衰减归档与超龄 `candidate` 清理；
3. 最后在剩余未过期的 `active` 记忆上执行第 6 节的聚类合并。

（保证已被时间衰减淘汰的旧条目不会触发多余的 LLM 合并，也不会因合并刷新 `updated_at` 而被意外“续命”。）

---

## 6. 存量相似记忆聚类与自动合并

### 6.1 分组与安全边界

对单个用户所有未过期（`expires_at` 为空或 `>= today`）且 `status = 'active'`、`enabled = 1`、`pinned = 0`、`locked = 0` 的记忆按严格桶键分组：
$$\text{bucket} = (\text{ledger\_id},\ \text{kind},\ \text{linked\_entity\_type},\ \text{linked\_entity\_id},\ \text{has\_expiry})$$
其中 `has_expiry` 区分永久记忆（`expires_at` 为空）与临时记忆（`expires_at` 非空）：
- 绝对禁止跨账本、跨分类、跨实体合并，也禁止永久记忆与临时记忆混并；
- 若两个临时记忆（`has_expiry = 1`）合并，主条目保留两者中较晚的 `expires_at` 日期。

### 6.2 双通道相似度计算

对每个条目构造标准文本 `[kind] title: content`（经 `ai_user_memory_sanitize_text` 清洗）：
1. **向量通道（优先）**：若配置允许 Embedding（`ai_embedding_allowed_for_privacy`）且当前桶条目数 ≥ 2，使用 `ai_embedding_generate_batch` 批量生成内存归一化向量，两两计算余弦相似度，阈值 `cos_sim >= 0.88` 判定为语义相似边。（不依赖 Qdrant 是否已完成异步索引，单测也可通过 Mock 覆盖。）
2. **词法回退通道**：当 Embedding 未配置、隐私模式为 `RATIO_ONLY`、或批量向量化失败时，使用 `ai_memory_lexical_overlap(text_a, text_b) >= 0.75` 作为相似边。

通过并查集（或 BFS 连通分量）将相似边聚为簇（每个簇至少 2 条，单用户单轮最多处理 10 个簇以避免耗时过长）。

### 6.3 主条目选举与分级合并策略

**主条目选举优先级**（保证手动记忆不被 AI 覆盖）：
1. `source = 'user'` 绝对优先于 `source = 'ai'`；
2. 其次比较 `hit_count` 较高者；
3. 其次比较正文长度较长者（信息更完整）；
4. 最后比较 `updated_at` 较新者、较小 `id`。

若一个簇中出现多条 `source = 'user'` 的记忆：**不自动合并**（在结果中跳过，避免擅自合并用户手写的多条独立记忆）；仅允许 `user + ai*` 或纯 `ai+` 簇合并。

**分级合并执行**（全流程包裹在单簇 `db_tx_scope` 事务中）：
- **情况 1：主条目为 `source = 'user'`**（其余均为 AI 冗余条目）
  - 保留主条目标题与正文一字不动；
  - 将从条目的 `hit_count` 累加到主条目；
  - 从条目全部置为 `archived`，`archive_reason = 'merged_duplicate'`，`merged_into_id = primary.id`。
- **情况 2：全簇均为 `source = 'ai'`**
  - **规则直并**：若从条目与主条目词法重叠度 ≥ `0.88` 或主条目已包含从条目正文（或仅剩 1 句重复描述），直接保留主条目，累加 `hit_count`，从条目归档为 `merged_duplicate`。
  - **LLM 融合**：否则若 LLM 可用且隐私模式允许（仅限 `AI_PRIVACY_FULL` 或本地 `ollama`；`AI_PRIVACY_QUANTIZED` 与 `AI_PRIVACY_RATIO_ONLY` 下禁止调用云端 LLM 融合，避免精确财务数值外泄或被量化改写），在送入 `csilk_ai_chat`（`temperature = 0.1`）前先经过 `ai_mask_pii_text()` 脱敏身份信息，要求输出纯 JSON `{"title":"...","content":"..."}`（`content <= 200` 字，保留全部关键数字/实体事实、去除重复）。校验非空并经 `ai_user_memory_sanitize_text` 清洗后更新主条目正文，累加 `hit_count`，从条目归档为 `merged_llm`；若 LLM 调用失败或解析异常，自动降级为规则直并（`merged_duplicate`）。
- **Outbox 同步**：事务提交前，对内容有更新的主条目入队 `upsert`，对所有被归档从条目入队 `delete`；提交后触发 `ai_memory_sync_kick(pool)`。

---

## 7. 用例接口、后台调度与前端设计

### 7.1 应用层与 HTTP API

- 新增 `backend/src/application/ai/memory_consolidation_usecases.c`（并在 `memory_usecases.h` 声明）：
  - `mf_memory_usecase_consolidate(void* pool, int64_t user_id, bool dry_run, csilk_json_t** out_data, int* out_code, char* out_msg, size_t msg_sz)`
  - **`dry_run = true` 语义**：只读模拟并输出预览结果，不写数据库、不入队 Outbox，且**不调用 `csilk_ai_chat`**（对将走 LLM 融合的簇直接返回当前 `primary_title` 与预计 `mode: "merged_llm"`，保持预览零 token 消耗与毫秒级响应）。
  - 返回结构：
    ```json
    {
      "checked_count": 42,
      "decayed_count": 3,
      "candidate_expired_count": 2,
      "merged_clusters": 1,
      "merged_archived_count": 2,
      "archived_ids": [12, 15, 21],
      "merges": [
        { "primary_id": 8, "primary_title": "...", "archived_ids": [21], "mode": "merged_llm" }
      ]
    }
    ```
- 新增 HTTP 路由（`ai_memory_lifecycle_controller.c` + `ai_memory_controller.c`）：
  - `POST /api/ai/memories/consolidate`（支持可选请求体 `{"dry_run": false}`）。
- 更新 `mf_memory_usecase_restore()`（`memory_lifecycle_usecases.c`）：恢复条目时清空 `archive_reason` 与 `merged_into_id`。

### 7.2 后台维护调度（`memory_sync.c`）

在 `ai_memory_sync_maintenance(void* pool)` 中新增每 24 小时（`86400s`）节流触发一次的整理轮次：
- 查询拥有 `active` 或 `candidate` 记忆的用户（每轮上限 `32` 名用户），逐一调用 `mf_memory_usecase_consolidate(pool, uid, false, ...)`。

### 7.3 前端集成

1. **`frontend/src/api/ai-memory.ts`**：
   - `AiUserMemory` 补充 `archive_reason?: string`、`merged_into_id?: number`。
   - 新增 `AiMemoryConsolidateResult` 类型与 `aiMemoryApi.consolidateMemories(dryRun?: boolean)`。
2. **`frontend/src/components/settings/AiMemoryManager.vue`**：
   - 在顶部操作区「健康检查」按钮旁新增「记忆整理」按钮（提示：自动清理超龄未命中 AI 记忆并合并相似条目）。
   - 整理完成后展示提示横幅（如「整理完成：衰减归档 X 条，超龄候选 Y 条，合并归档 Z 条」）并刷新列表与状态计数。
3. **`frontend/src/components/settings/AiMemoryCard.vue`**：
   - 当 `memory.status === 'archived'` 且 `archive_reason` 非空时展示原因标签：
     - `decay_unused` → `长期未命中自动衰减`
     - `candidate_expired` → `待审核超时归档`
     - `merged_duplicate` / `merged_llm` → `已合并至 #${merged_into_id}`（点击「恢复为生效中」可随时还原）。

---

## 8. 代码拆分与测试规划

- **文件行数约束**：所有新增与修改的 C / TS / Vue 文件严格 `< 800` 行；检索评分与合并算法拆分到 `memory_ranker.c`、`memory_consolidation_usecases.c`（必要时可拆 `memory_merge_helper.c`）以保持单文件精简。
- **后端单测**：
  - `test_ai_memory_decay_merge.c`（新增）：覆盖 `effective_age` 连续衰减排序、AI vs `user`/`pinned`/`locked` 保护边界、`fact`(90d)/`preference`(180d)/`rule`(不归档)/`candidate`(30d) 自动归档、`user+ai` 与纯 `ai` 向量/词法聚类合并（含 `hit_count` 累加、跨实体隔离、`restore` 清理归档标记、Outbox 同步入队）。
- **后端构建与全量回归**：`./backend/tests/run_isolated.sh build backend/build-asan`、`./backend/tests/run_isolated.sh unit backend/build-asan`、`./scripts/check_line_limits.sh`、`./scripts/check_db_contract.sh`、`./scripts/check_migration_versions.sh`。
- **前端测试**：扩展 `frontend/tests/ai-memory-and-action-card.spec.ts` 覆盖「记忆整理」触发与已归档原因标签展示，运行 `typecheck`、`lint`、`format:check`、`test:desktop` / `test:isolated`。

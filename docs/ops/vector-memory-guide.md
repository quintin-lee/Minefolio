# AI 长期记忆外部向量数据库（Qdrant）启用指南

Minefolio 的 AI 长期记忆系统默认使用内建本地检索（置顶记忆优先 + 关键词/同义词扩展 + 时间权重），无需部署外部向量库即可开箱运行。

当长期记忆条目增多，或需要**跨词语义召回**（例如查询“纳指 ETF 适合加仓吗”命中“保守型，单股不超 10%”）以及**AI 自动记忆语义去重合并**时，可以按本文启用 **Qdrant 外部向量数据库 + OpenAI 兼容 `/embeddings` 接口** 组成混合检索（RRF 融合）。

---

## 兼容性与自动迁移

- **双数据库兼容**：同时支持 SQLite 与 PostgreSQL，后端启动时自动执行 `V053` 与 `V054` 迁移（`V053` 补充生命周期字段与 `ai_memory_sync_outbox` 异步队列；`V054` 新增 `ai_messages.memory_refs` 持久化溯源列及 `ai_user_memories` 的 `linked_entity_type` / `linked_entity_id` / `stale_reason`）。
- **零侵入回退**：当未配置 Qdrant、Qdrant 服务不可达或 Embedding 请求失败时（触发 3 次连续失败 / 60 秒熔断器保护），对话链路自动回退为本地 BM25/同义词混合检索，记忆写入仍先落主库并进入 Outbox 重试（支持合并去重、指数退避、最多 16 条批量 Embedding/Upsert 及 CURL 连接复用），不会阻塞聊天。
- **独立持久化**：Qdrant 容器数据挂载于 `minefolio-qdrant` 卷；主库（SQLite / PostgreSQL）始终为唯一权威数据源，Qdrant 数据随时可通过「重建向量索引」恢复。

---

## 1. 启动 Qdrant 服务

### 方式 A：使用内置 Docker Compose `vector` profile（推荐）

`docker-compose.yml` 已内置可选 `qdrant` 服务（默认关闭，仅在激活 `vector` profile 时启动）：

1. 编辑 `.env` 文件，设置 `COMPOSE_PROFILES`（可与 `postgres`、`im` 组合）：

   ```env
   # 仅启用 Qdrant
   COMPOSE_PROFILES=vector

   # 若同时启用了 PostgreSQL 和 Qdrant
   # COMPOSE_PROFILES=postgres,vector
   ```

2. 启动或重建服务：

   ```bash
   docker compose up -d
   # 或者不改 .env，命令行临时指定 profile：
   # docker compose --profile vector up -d
   ```

3. 确认容器健康状态：

   ```bash
   docker compose ps
   ```

   等待 `minefolio-qdrant` 状态变为 `healthy`（容器内服务地址为 `http://qdrant:6333`）。

### 方式 B：连接外部或自建 Qdrant

如果已有独立部署的 Qdrant（本地 Docker、Kubernetes 或 Qdrant Cloud）：

- 保持 `.env` 中的 `COMPOSE_PROFILES` 不包含 `vector`；
- 确保 `minefolio` 容器或宿主进程网络可达该 Qdrant HTTP 端口（如 `6333` 或 `https://...`）；
- 若开启了鉴权，准备好对应的 `API Key`。

---

## 2. 配置 Qdrant 与 Embedding 端点

系统支持两种配置方式：**Web 管理界面** 或 **环境变量**。

> [!IMPORTANT]
> **环境变量优先级更高**：`.env` / 容器环境中任何**非空**的 `MINEFOLIO_VECTOR_*`、`MINEFOLIO_EMBEDDING_*` 变量都会覆盖 Web 界面与数据库里保存的对应配置。如果希望主要通过 Web 界面切换或调整配置，请保持 `.env` 中的这些变量为注释或留空状态。

### 方式 A：通过 Web 界面配置（推荐）

1. 登录 Minefolio Web 端，进入 **设置 → AI 设置**（[AiProviderManager](frontend/src/components/settings/AiProviderManager.vue) 中的「长期记忆外部向量索引」区域）。
2. 将 **向量检索引擎** 切换为 `Qdrant 外部向量库（语义混合检索 + 近似去重）`。
3. 填写连接与向量化参数：
   - **Qdrant 地址**：内置 Compose 部署填 `http://qdrant:6333`；本地源码直跑通常为 `http://127.0.0.1:6333`。
   - **Qdrant API Key**：无鉴权可留空（更新时留空保持原密钥，填写 `__CLEAR__` 清空）。
   - **Collection 名称**：默认 `minefolio_memories`。
   - **Embedding 服务商 / 自定义 Base URL**：
     - 可直接下拉选择已配置的 AI 服务商（例如 Ollama 或 OpenAI 兼容服务商）复用其地址与密钥；
     - 也可留空服务商并单独填写 **自定义 Embedding Base URL**（需兼容 OpenAI `POST <base_url>/embeddings` 接口）。
   - **Embedding 模型**：例如本地推荐 `bge-m3` / `nomic-embed-text`，云端常用 `text-embedding-3-small`。
   - **向量维度**：保持 `0` 表示按首条 Embedding 响应自动探测并创建 Qdrant Collection。
4. 点击 **「测试向量库与 Embedding 连通性」**，确认提示 Qdrant 与 Embedding 均为正常后保存设置。

### 方式 B：通过环境变量固定配置

在 `.env` 中按场景选择本地或云端模板（完整注释见 `.env.example`）：

**场景 1：本地 Ollama Embedding（容器访问宿主机 Ollama）**

```env
COMPOSE_PROFILES=vector
MINEFOLIO_VECTOR_DRIVER=qdrant
MINEFOLIO_VECTOR_ENDPOINT=http://qdrant:6333
MINEFOLIO_VECTOR_COLLECTION=minefolio_memories

MINEFOLIO_EMBEDDING_PROVIDER=ollama
MINEFOLIO_EMBEDDING_BASE_URL=http://host.docker.internal:11434/v1
MINEFOLIO_EMBEDDING_MODEL=bge-m3
MINEFOLIO_EMBEDDING_DIM=0
```

**场景 2：云端 OpenAI 兼容 `/embeddings` 接口**

```env
COMPOSE_PROFILES=vector
MINEFOLIO_VECTOR_DRIVER=qdrant
MINEFOLIO_VECTOR_ENDPOINT=http://qdrant:6333
MINEFOLIO_VECTOR_COLLECTION=minefolio_memories

MINEFOLIO_EMBEDDING_PROVIDER=openai
MINEFOLIO_EMBEDDING_BASE_URL=https://api.openai.com/v1
MINEFOLIO_EMBEDDING_API_KEY=sk-...
MINEFOLIO_EMBEDDING_MODEL=text-embedding-3-small
MINEFOLIO_EMBEDDING_DIM=0
```

> 若在 Linux 宿主机上通过 Docker 容器访问宿主机的 Ollama/TEI（`host.docker.internal`），请在宿主机确认 Ollama 监听地址（例如 `OLLAMA_HOST=0.0.0.0:11434`）并在需要时于 `docker-compose.yml` 为 `minefolio` 服务补充 `extra_hosts: ["host.docker.internal:host-gateway"]`。

---

## 3. 回填存量记忆（重建向量索引）

在首次启用 Qdrant 之前创建的记忆不会自动全量发送向量化：

1. 进入 **设置 → AI 长期记忆**（或在移动端对话抽屉打开 **AI 长期记忆**）。
2. 顶部状态栏（`AiMemoryVectorStatusBar`）会显示当前 `driver`、健康状态、**已向量化 / 启用总数 / 队列数**，以及异常告警（`failed_outbox`、`stale_model_count`、`dimension_mismatch`、`privacy_blocked`）。
3. 点击 **「重建索引」**，后端会将当前用户所有处于 `active` 且启用的长期记忆重新写入 `ai_memory_sync_outbox`，由后台异步线程批量调用 Embedding 并同步至 Qdrant。
4. 若状态栏提示 **「失败 N 条」**，可直接点击 **「重试失败队列」**（`POST /api/ai/memories/vector/retry-failed`）重新唤醒死信任务；若切换模型导致 **「模型变更待重算 N 条」**，点击 **「重建索引」** 即可逐批重算刷新。

> [!WARNING]
> **更换 Embedding 模型且维度发生变化时**：Qdrant Collection 一旦按固定维度创建便不可直接写入不同维度的向量。当状态栏提示 `dimension_mismatch`（显示当前集合维度与 `expected_dim` 对比）时，系统管理员可在状态栏直接点击 **「重建集合」**（二次确认后调用 `POST /api/ai/memories/vector/reset-collection` 删除旧集合并全量重新入队），或修改为新的 **Collection 名称** 后再执行「重建索引」。

---

## 4. 隐私模式（`ratio_only`）安全约束

当用户或系统开启 **「纯比例模式 (`ratio_only`)」** 时：

- **字段级金额脱敏**：记忆读/搜/列表返回（`list_user_memories`、`search_past_sessions` 等）以及注入给模型的提示词文本都会经过金融敏感金额词干与数字区间清洗，仅保留偏好/比例语义。
- **云端向量严格隔离**：系统禁止将记忆原文发送至云端 Embedding 服务（即使已配置云端 `embedding_base_url` 或 `openai` 服务商），状态接口会标记 `privacy_blocked=true`；仅本地/内网端点（`ollama`、回环/私网 IP、Docker 内部单标签服务名）可执行向量化与语义检索。
- **管理员探测权限**：`POST /api/ai/memories/vector/test` 仅限管理员调用，防止普通用户利用连通性探测接口进行内网 SSRF 探测。

---

## 5. 混合召回、候选提炼与生命周期管理

- **RRF 校准检索 + 短缩写保护 + 分层注入**：将纯相关性（BM25 仅对命中词计算 rank + 向量结合 RRF 与相似度绝对分）与业务先验分开融合；保留 `ETF` / `DCA` / `LPR` 等金融短缩写词召回并结合近期多轮对话构建增强查询（配合 256 槽 query embedding LRU 缓存降低重复延迟）；当高相关记忆超出 token 预算时，保留 Top-K 全文并以紧凑索引行展示其余关联标题（失效实体自动降权并附确认提示）。
- **后台候选记忆提炼（`candidate` → `active`）**：采用节流自动触发及摘要联动机制，注入已有活跃记忆供去重参考，解析 `op`（`create`/`update`/`conflict`）、`confidence` 与 `evidence`；冲突更新自动暂存为 `upd_*` 候选避免静默覆盖，无向量配置时启用词法近似去重 fallback；Web 与移动端均支持「采纳 / 归档 / 恢复」与「健康检查 / 一键归档冷事实」。
- **中短会话主题摘要 + 情景记忆混合检索（`search_past_sessions`）**：不仅长对话触发完整摘要，≥4 轮（≥8 条消息）的中短会话也会节流生成 1–2 句轻量主题摘要并经周期维护统一落库、以 `doc_type="session_summary"` 同步至 Qdrant，支持跨历史会话 IDF + 向量混合检索（IM 渠道同步对齐）。
- **周期维护与持久化溯源**：后台维护任务每隔 6 小时执行一次失效实体巡检并自动清理过期记忆向量；每次对话和工作流报告注入的 `memory_refs` 都会在前端流式事件（`memory_context`）与 `ai_messages.memory_refs` 中双端保存，支持一键「停用 / 锁定 / 撤销删除 / 相似合并」，`locked=1` 记忆禁止 AI 工具自动修改或删除。

---

## 6. 相关 API 与排查参考

| 接口 | 说明 |
| :--- | :--- |
| `GET /api/ai/memories` | 列表查询（支持 `status=active\|candidate\|archived\|all`，返回各状态计数 `counts`） |
| `POST /api/ai/memories/:id/approve` | 将 `candidate` 候选记忆审核采纳为 `active` |
| `POST /api/ai/memories/:id/restore` | 将 `archived` 记忆恢复为 `active`（自动清除已过期的 `expires_at`） |
| `POST /api/ai/memories/batch` | 批量操作（`approve` / `restore` / `archive` / `delete` / `enable` / `disable` / `lock` / `unlock`） |
| `GET /api/ai/memories/export` | 导出全量记忆（`format=json` 或 `format=markdown`） |
| `POST /api/ai/memories/import` | 导入 JSON 记忆数组（支持 `conflict_mode=skip\|overwrite`） |
| `POST /api/ai/memories/distill` | 手动触发指定会话（`session_id`）的候选记忆后台提炼 |
| `POST /api/ai/memories/check-stale` | 检查关联实体（账户/资产/分类/账本）是否删除/归档，并识别 >120 天零命中的冷事实 |
| `GET /api/ai/memories/vector/status` | 查询向量引擎配置、索引进度及 `failed_outbox` / `stale_model_count` / `privacy_blocked` / `dimension_mismatch` / `collection_dim` / `expected_dim` |
| `POST /api/ai/memories/vector/test` | 测试 Qdrant 与 Embedding 连通性及返回维度（仅管理员） |
| `POST /api/ai/memories/vector/reindex` | 将当前用户全部 `active` 启用记忆重新入队同步至 Qdrant |
| `POST /api/ai/memories/vector/retry-failed` | 重新入队当前用户已达最大重试次数的 `failed_outbox` 失败任务 |
| `POST /api/ai/memories/vector/reset-collection` | 删除当前 Qdrant 集合并重置全部向量索引状态重新入队（仅管理员） |

**常见问题排查**：

- **界面修改 Qdrant 配置不生效**：检查 `.env` 是否设置了非空 `MINEFOLIO_VECTOR_DRIVER` / `MINEFOLIO_EMBEDDING_*` 覆盖了数据库配置。
- **状态页显示「维度不匹配 (`dimension_mismatch`)」**：说明当前 Embedding 输出维度与 Qdrant 已有 Collection 维度不一致，管理员可直接点击状态栏 **「重建集合」**，或更换新 Collection 名称后执行「重建索引」。
- **状态页显示「模型变更待重算」**：说明已更换同维度的 Embedding 模型，点击 **「重建索引」** 即可用新模型覆盖旧向量。
- **状态页显示「已启用」但检索无向量命中**：检查是否被 `privacy_blocked`（`ratio_only` + 云端 Embedding）拦截，或是否尚未执行「重建索引」。
- **Outbox 一直处于待同步或出现 `failed_outbox`**：单个 Outbox 任务采用指数退避重试，连续失败达到 5 次后会记为 `failed_outbox`；修复连通性或凭证后点击 **「重试失败队列」** 即可恢复同步。

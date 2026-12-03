# AI 长期记忆外部向量数据库（Qdrant）启用指南

Minefolio 的 AI 长期记忆系统默认使用内建本地检索（置顶记忆优先 + 关键词/同义词扩展 + 时间权重），无需部署外部向量库即可开箱运行。

当长期记忆条目增多，或需要**跨词语义召回**（例如查询“纳指 ETF 适合加仓吗”命中“保守型，单股不超 10%”）以及**AI 自动记忆语义去重合并**时，可以按本文启用 **Qdrant 外部向量数据库 + OpenAI 兼容 `/embeddings` 接口** 组成混合检索（RRF 融合）。

---

## 兼容性与自动迁移

- **双数据库兼容**：同时支持 SQLite 与 PostgreSQL，后端启动时自动执行 `V053` 迁移（为 `ai_user_memories` 补充生命周期字段并创建 `ai_memory_sync_outbox` 异步同步队列）。
- **零侵入回退**：当未配置 Qdrant、Qdrant 服务不可达或 Embedding 请求失败时，对话链路自动回退为本地关键词检索，记忆写入仍先落主库并进入 Outbox 重试，不会阻塞聊天。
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

1. 进入 **设置 → AI 长期记忆**。
2. 顶部状态栏会显示当前 `driver`、是否启用、以及 **已索引 / 启用总数 / 待同步队列数**。
3. 点击 **「重建向量索引」**，后端会将当前用户所有处于 `active` 且启用的长期记忆重新写入 `ai_memory_sync_outbox`，由后台异步线程逐条调用 Embedding 并写入 Qdrant。

> [!WARNING]
> **更换 Embedding 模型且维度发生变化时**：Qdrant Collection 一旦按固定维度创建便不可直接写入不同维度的向量。请修改为新的 **Collection 名称**（例如 `minefolio_memories_v2`）或在 Qdrant 中删除旧 Collection，再点击「重建向量索引」。

---

## 4. 隐私模式（`ratio_only`）安全约束

当用户或系统开启 **「纯比例模式 (`ratio_only`)」** 时：

- 系统严格禁止将未脱敏的记忆原文发送至云端 Embedding 服务（即使已配置云端 `embedding_base_url` 或 `openai` 服务商）。
- 仅本地/内网 Embedding 端点（`ollama` 驱动、回环/私网 IP、或 Docker 内部单标签服务名如 `http://ollama:11434/v1`、`http://tei:8080/v1`）允许在 `ratio_only` 模式下执行向量化与语义检索。
- 若当前为 `ratio_only` 且配置的是云端 Embedding，系统会自动跳过外部向量检索并回退本地关键词检索。

---

## 5. 相关 API 与排查参考

| 接口 | 说明 |
| :--- | :--- |
| `GET /api/ai/memories/vector/status` | 查询当前生效向量引擎配置、启用记忆数、已向量化数与 Outbox 待同步数 |
| `POST /api/ai/memories/vector/test` | 测试传入（或当前）Qdrant 健康状态与 Embedding 端点连通性、返回探测维度与本地判定 |
| `POST /api/ai/memories/vector/reindex` | 将当前用户全部 `active` 启用记忆重新入队同步至 Qdrant |

**常见问题排查**：

- **界面修改 Qdrant 配置不生效**：检查 `.env` 是否设置了非空 `MINEFOLIO_VECTOR_DRIVER` / `MINEFOLIO_EMBEDDING_*` 覆盖了数据库配置。
- **状态页显示「已启用」但检索无向量命中**：检查「设置 → AI 长期记忆」是否已点击过「重建向量索引」，以及 Qdrant 日志与后端日志中是否存在 Embedding URL 不可达或 SSRF 校验拦截提示。
- **Outbox 一直处于待同步或停止重试**：单个 Outbox 任务连续失败达到 5 次后会停止自动重试，修复连通性或维度配置后点击「重建向量索引」即可重新入队。

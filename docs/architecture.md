# Minefolio — 架构与设计说明书 (Architecture & Design Specification)

> 版本: 2026-12-28 v1.6.6
> 适用范围: 仓库 HEAD (`master` 分支)  
> 受众: 研发、运维、安全审计、二次开发

---

## 0. 摘要 (TL;DR)

Minefolio 是一个**自托管的个人财务与投资追踪平台**,支持多账户类型(现金、银行、信用卡、贷款)、多资产持仓(股票/基金/债券/加密货币,含完整成本基础与盈亏)、AI 对话式记账、定投(DCA)计划、被动现金流台账、多账本协作与 CSV 导入导出。**后端采用 C23 + csilk HTTP 框架 (FetchContent) + 分层架构 (Domain/Application/Infrastructure/Interfaces) + 128 位定点 Financial Core + 事件溯源 Ledger Engine (检查点快照增量重建) + 统一 AI Runtime (8 大子系统解耦与 Agent Loop)**;**前端采用 Vue 3 + TypeScript SPA**;**移动端使用 Capacitor + sql.js WASM 完全离线运行**。本文档按"总-图-分"黄金法则,从物理拓扑、模块分解、数据模型、关键数据流、部署拓扑、安全边界六个维度给出完整工程级架构说明。

---

## 1. 系统整体架构

### 1.1 总 (Overview)

Minefolio 采用**经典三层 B/S 架构 + 四层 C 后端分层 + 原生桌面双端 + 离线移动子端**。HTTP 层(Interface Controllers)只做协议解析与响应封装,应用层(Usecases)负责用例编排,领域层(Domain)定义纯业务规则与实体契约,基础设施层(Infrastructure)实现仓储契约。Financial Core 提供 128 位定点高精度金融数学与强类型领域模型,按 ADR-006 契约从交易、日常收支、结构化账单导入及账户余额对账命令入口即接收十进制字符串直接进入 128 位 `decimal_t`/`money_t` 计算,仓储读取统一 `CAST(... AS TEXT)` 且零 `mf_sql_bind_f64`（详见 `docs/adr/ADR-006-fixed-point-boundary-string-contract.md`）;Ledger Engine 作为统一账本核心,实现事件溯源与状态重算;AI Runtime 作为统一智能运行时,提供 Session、Context、Model、Tool、Workflow、Policy、Trace、Memory 8 大子系统与自主 Agent Loop 状态机。前端 Vue 3 SPA 桌面端通过 nginx 反向代理与 C 后端通信,Linux/Windows 原生桌面壳分别基于 GTK3+WebKitGTK（支持本地内置引擎 + 远程服务端双模式）和 Win32+Edge WebView2（瘦客户端）承载同套前端,移动端通过 Capacitor WebView 加载 dist-mobile 产物并使用内嵌 sql.js WASM 在本地 SQLite 中离线工作（联网同步写操作经模块化 `SyncEngine` 注入 `sync:<table>:<uuid>` `Idempotency-Key` 幂等键）。

### 1.2 图 (Diagram)

```mermaid
%%{init: {
  'theme': 'base',
  'themeVariables': {
    'background': '#2E3440','primaryColor': '#81A1C1','primaryBorderColor': '#4C566A',
    'primaryTextColor': '#ECEFF4','secondaryColor': '#3B4252','secondaryBorderColor': '#434C5E',
    'secondaryTextColor': '#D8DEE9','lineColor': '#81A1C1','textColor': '#ECEFF4',
    'mainBkg': '#3B4252','nodeBorder': '#4C566A','clusterBkg': '#2E3440',
    'clusterBorder': '#4C566A','titleColor': '#ECEFF4','edgeLabelBackground': '#3B4252',
    'nodeTextColor': '#ECEFF4'
  },
  'flowchart': {'htmlLabels': true, 'curve': 'basis'}
}}%%
graph TB
    subgraph clients["fa:fa-users 客户端层"]
        browser["fa:fa-globe 浏览器<br/>Vue 3 SPA (桌面)"]
        mobile["fa:fa-mobile-alt Android/iOS<br/>Capacitor + sql.js WASM"]
    end

    subgraph edge["fa:fa-shield-alt 边缘层 (生产)"]
        nginx["fa:fa-traffic-light Nginx<br/>:80 静态托管 + /api 反代"]
    end

    subgraph backend["fa:fa-server 后端进程 (C23 + csilk)"]
        interfaces["fa:fa-plug Interfaces<br/>HTTP Controllers<br/>interfaces/http/controllers/"]
        app["fa:fa-cogs Application<br/>Usecases<br/>application/*/"]
        domain["fa:fa-shield-alt Domain<br/>Entities + Rules<br/>domain/*/"]
        infra["fa:fa-hdd Infrastructure<br/>Repo Impl<br/>infrastructure/repositories/"]
        core["fa:fa-calculator Financial Core<br/>128-bit decimal + strong types"]
        ledger["fa:fa-balance-scale Ledger Engine<br/>event sourcing + rebuild"]
        shared["fa:fa-wrench Common<br/>DB/JWT/Balance/TxTypes/AI Config"]
        ai["fa:fa-robot Unified AI Runtime<br/>session/context/model/tool/workflow/policy/trace/memory"]
        market["fa:fa-chart-line Market Scheduler<br/>异步行情拉取"]
    end

    subgraph data["fa:fa-database 数据层"]
        sqlite[("fa:fa-database SQLite<br/>文件: data/minefolio.db")]
        pg[("fa:fa-database PostgreSQL<br/>可选生产部署")]
    end

    subgraph external["fa:fa-cloud 外部服务"]
        llm["fa:fa-brain LLM Provider<br/>DeepSeek / OpenAI 兼容"]
        quotes["fa:fa-money-bill-wave 行情源<br/>EastMoney / Tencent / Yahoo / Crypto"]
    end

    browser -->|"/api/* JWT+CSRF"| nginx
    mobile -->|"离线写本地 WASM<br/>联网时同步"| nginx
    nginx -->|"HTTP/1.1 转发"| interfaces
    interfaces --> app
    app --> domain
    domain --> infra
    infra --> core
    app --> ledger
    app --> shared
    ai --> app
    ai -->|"model/policy/runtime/tools/workflow/memory"| shared
    market --> quotes
    market --> infra
    ai -->|"SSE: POST /api/ai/chat"| llm
    infra --> sqlite
    infra -.-> pg
```

### 1.3 分 (Breakdown)

| 组件 | 职责 | 关键文件 |
|------|------|----------|
| **Vue 3 SPA (桌面)** | 单页应用,Vue Router + Pinia,Element Plus UI,本地无状态 | `frontend/src/main.ts`、`router/index.ts` |
| **Linux 桌面壳 (`desktop/`)** | GTK3 + WebKitGTK 4.1 双模式壳：默认单进程内嵌 `minefolio_core` 本地引擎，支持 `--url` / `Ctrl+Shift+S` 切换远程服务端（`desktop.ini` 持久化） | `desktop/src/{main,desktop_env,desktop_config,setup_page,embedded_server,window_gtk3}.c` |
| **Windows 桌面壳 (`desktop-win/`)** | Win32 + Edge WebView2 轻量瘦客户端，连接任意自托管 Minefolio 服务端 | `desktop-win/src/{main,config,setup_page,window_win32}.cpp` |
| **Capacitor Mobile** | 同一份 API 层,内嵌 sql.js WASM 做离线 SQLite，`SyncEngine` 对离线写入携带持久化 `sync:<table>:<uuid>` 幂等键防重放 | `frontend/src/main-mobile.ts`、`sync/` |
| **Nginx** | 静态托管 `frontend/dist` + `/api/*` 反代到 `:8080` | `nginx/nginx.conf` |
| **Interfaces Layer** | 纯委托型 HTTP Controllers,仅做参数提取 + 调用 usecase + 响应封装 | `backend/src/interfaces/http/controllers/` (37 个控制器) |
| **Application Layer** | 每个业务域独立的 Use Case 编排模块（已将超大模块按职责拆分为单文件 <800 行的子模块）,编排领域规则 + Financial Core + Ledger Engine | `backend/src/application/*/` (26 个域) |
| **Domain Layer** | 纯业务实体、仓储契约接口、业务规则;零外部依赖 | `backend/src/domain/*/{entity,repository,rules}.{h,c}` (25 个域目录) |
| **Infrastructure Layer** | 实现 Domain Repository 契约,执行 SQL,返回领域实体；含数据库适配器与 SQLite 热备份 (`db_backup.c`) | `backend/src/infrastructure/repositories/*_repo_impl.c` (40 个) |
| **Financial Core** | **新增 v1.0**: 128 位定点高精度金融数学 + 强类型领域模型 | `backend/src/core/financial/` |
| **Ledger Engine** | **新增 v1.0**: 事件溯源账本,原子 `ledger_apply_tx` / `ledger_reverse_tx`,支持 `ledger_rebuild_*` | `backend/src/core/ledger/` |
| **Common** | 跨域通用: DB 池、JWT (HS256)、RSA-OAEP、tx_type 注册表、balance 符号翻转、RBAC 视野过滤（CSV、bcrypt 与 TOTP 2FA 基于 `csilk v2.0.3` + `csilk-ai v2.1.1` + `cmod v0.1.0` 基线本地化于 `common/mf_{csv,bcrypt,totp}.{c,h}`） | `backend/src/common/` |
| **Unified AI Runtime** | **统一 AI 运行时架构**: 彻底解耦 Controller/Workflow 与 LLM 直接调用;session(会话持久化与标题)、context(统一容器与状态机)、model(模型提供者适配与估算)、tools(78 个内置工具注册项与 MCP)、policy(五级风控与防重放)、trace(端到端Span与成本统计)、memory(滑动窗口截断与系统提示词保护)、workflow(工作流编排与 13 个内置工作流) | `backend/src/services/ai/{runtime,memory,model,policy,tools,trace,workflow,workflows}/*.c/.h` |
| **Scheduler & Market** | 后台调度中心（5 段式 Cron + 动态休眠）+ 多源行情与汇率定时拉取 (`quote_driver` 东方财富/腾讯/Yahoo/Crypto) + 微信/Webhook 推送 | `backend/src/core/scheduler/`、`backend/src/services/{market,notification}/` |
| **IM Gateway (`gateway/`)** | 独立零依赖 Node.js 网关，支持 QQ (OneBot v11) / 微信 (iLink) 对话查账、图片小票 OCR 草案与 `确认`/`取消`/`待确认` 控制指令；支持 `X-Gateway-Token` 托管路由（`/api/gateway/im/*`）与兼容 `/api/im/*` | `gateway/{index.js,lib/media.js,adapters/,ilink/}` |
| **Migration Engine** | **原生 C 语言版本化迁移引擎**: 托管于 csilk 框架驱动层（`<csilk/drivers/db/migration.h>`，当前基线 `csilk v2.0.3`），提供 Flyway 规范发现与严格版本排序（`V001`~`V067`，含 66 组脚本，跳过 `V063`）、SHA-256 CRLF 规范化防篡改校验和、分布式互斥锁 (`schema_migration_lock`)、PostgreSQL 原生 Prepared Statement 支持，以及自动基线 (Auto-Baseline) 平滑升级 | `backend/sql/migrations/` (66 组脚本), `<csilk/drivers/db/migration.h>` |
| **SQLite / PostgreSQL** | 数据持久化;通过 `csilk_db_pool_t` 连接池，支持 PostgreSQL 原生 Prepared Statement (`?` -> `$N`) | `backend/sql/migration.sql`、`migration_postgres.sql` (57 张基线表) + `V060`–`V066` 增量 (共 63 张业务表) |

**DDD 域覆盖状态（25 个 Domain 目录 / 26 个 Application 目录）:**

| 域 | Domain | Application | Infrastructure | Interfaces | 状态 |
|----|:------:|:-----------:|:--------------:|:----------:|:----:|
| tag / category / ledger | ✅ | ✅ | ✅ | ✅ | ✅ 已完成 |
| daily_expense / transfer / dca | ✅ | ✅ | ✅ | ✅ | ✅ 已完成 |
| recurring (账单/订阅/贷款摊还) | ✅ | ✅ | ✅ | ✅ | ✅ 已完成 (`V059` + `amortization`) |
| report / file / import_export | ✅ | ✅ | ✅ | ✅ | ✅ 已完成 (含跨域隔离) |
| auth / ai / market | ✅ | ✅ | ✅ | ✅ | ✅ 已完成 |
| asset / account / transaction | ✅ | ✅ | ✅ | ✅ | ✅ 已完成 |
| portfolio / cashflow / mcp | ✅ | ✅ | ✅ | ✅ | ✅ 已完成 |
| scheduler / skill / task | ✅ | ✅ | ✅ | ✅ | ✅ 已完成 |

**AI 子系统状态:**

| 组件 | 状态 | 说明 |
|------|:----:|------|
| AI Tools (78 个内置工具注册项 + MCP；22 个 `internal_only`，56 个对 LLM 可见) | ✅ | 经 Policy 五级风控与 `ai_repo_impl` 等仓储访问数据 |
| AI Workflows (13 个注册工作流) | ✅ | 支持条件分支与 Saga 补偿钩子（当前 13 个内置只读工作流按线性步进执行）委托 Runtime 执行 |
| AI Runtime + Skills + News | ✅ | 独立运行时 + Skills (`V022`) + Market Pulse (`V024`/`V028`) |

> **说明**: Legacy `repositories/` 目录已完全删除，全部 SQL 统一收敛于 `infrastructure/repositories/`（40 个 `*_repo_impl.c` + `asset_repo_write.c`）。

**通信协议清单:**

| 路径族 | 协议 | 鉴权 | 备注 |
|--------|------|------|------|
| `/api/auth/*` | HTTP/1.1 JSON | 无(setup/login)→ JWT | 写入操作受 `rate_limit_auth_middleware` 限流 |
| `/api/*` (其余) | HTTP/1.1 JSON | Bearer JWT (HS256) | 写入操作受 CSRF 保护 (Cookie `csrf_token` + `X-CSRF-Token` 头) |
| `/api/ai/chat`、`/api/ai/workflows/run` | HTTP/1.1 + SSE (`text/event-stream`) | Bearer JWT | 流式 `event: delta\|done\|error` |
| 静态资源 | HTTP/1.1 | 无 | 由 csilk 内置 `csilk_app_static()` 托管,生产由 Nginx 接管 |
| 桌面→后端 | 直接连接 `:8080` (开发) / 经 Nginx (生产) | 同上 | Vite 代理 `/api` → `:8080` |
| 移动端→后端 | 直接连接或经 Nginx | 同上 | 支持动态配置 (`localStorage`) 与 `VITE_API_URL` 编译期回退 |
| 移动端离线 | 无网络 | N/A | sql.js WASM + 本地 SQLite |

---

## 2. 后端分层架构 (Domain-Driven Layering)

### 2.1 总

Minefolio 后端采用**严格单向依赖的四层 DDD 架构** + **两层辅助核心**:

```
Interfaces (HTTP) → Application (Use Cases) → Domain (Entities + Rules) → Infrastructure (SQL Repos)
                                                      ↑
                                      Financial Core (decimal_t/money_t) + Ledger Engine (事件溯源)
```

每层**MUST NOT** 向上依赖,可向下调用。Domain 层零外部依赖,是纯粹的业务规则所在。

### 2.2 图

```mermaid
%%{init: {
  'theme': 'base',
  'themeVariables': {
    'background': '#2E3440','primaryColor': '#81A1C1','primaryBorderColor': '#4C566A',
    'primaryTextColor': '#ECEFF4','secondaryColor': '#3B4252','secondaryBorderColor': '#434C5E',
    'secondaryTextColor': '#D8DEE9','lineColor': '#81A1C1','textColor': '#ECEFF4',
    'mainBkg': '#3B4252','nodeBorder': '#4C566A','clusterBkg': '#2E3440',
    'clusterBorder': '#4C566A','titleColor': '#ECEFF4','edgeLabelBackground': '#3B4252',
    'nodeTextColor': '#ECEFF4'
  },
  'flowchart': {'htmlLabels': true, 'curve': 'basis'}
}}%%
graph TB
    subgraph main["fa:fa-door-open main.c 入口"]
        db_init["fa:fa-database DB init<br/>> migrations"]
        auth_init["fa:fa-key RSA key init"]
        ai_init["fa:fa-robot AI runtime init"]
        market_start["fa:fa-clock market scheduler start"]
        routes["fa:fa-route 路由注册<br/>(34 组路由 / 37 个控制器)"]
    end

    subgraph ctrl_new["fa:fa-plug Interfaces 层"]
        auth_ctrl["fa:fa-key auth_controller<br/>api_auth_*"]
        ai_ctrl["fa:fa-robot ai_controller<br/>ai_usecase_*"]
        market_ctrl["fa:fa-chart-line market_controller<br/>market_usecase_*"]
        tx_ctrl["fa:fa-exchange-alt tx_controller"]
        other_ctrl["... 37 个控制器"]
    end

    subgraph app["fa:fa-cogs Application Layer"]
        auth_uc["fa:fa-key auth_usecases<br/>register/login/2fa/oauth"]
        ai_uc["fa:fa-robot ai_usecases<br/>sessions/messages/workflows"]
        mkt_uc["fa:fa-chart-line market_usecases<br/>sync/quote/exchange_rates"]
        tx_uc["fa:fa-exchange-alt tx_usecases<br/>create/update/delete/query"]
        asset_uc["fa:fa-wallet asset_usecases"]
        portfolio_uc["fa:fa-pie-chart portfolio_usecases"]
        cashflow_uc["fa:fa-money-bill-wave cashflow_usecases"]
    end

    subgraph domain["fa:fa-shield-alt Domain Layer"]
        auth_dom["fa:fa-key auth rules<br/>username/password/backup code"]
        ai_dom["fa:fa-robot ai rules<br/>session_title/context_window/cost"]
        mkt_dom["fa:fa-chart-line market rules<br/>quote_source/validation"]
        tx_dom["fa:fa-exchange-alt tx rules<br/>type validation/direction"]
        asset_dom["fa:fa-wallet asset rules<br/>is_investment/is_liability"]
        port_dom["fa:fa-pie-chart portfolio rules"]
        cf_dom["fa:fa-money-bill-wave cashflow rules"]
    end

    subgraph infra["fa:fa-hdd Infrastructure Layer"]
        auth_repo["fa:fa-database auth_repo_impl<br/>users/2fa/oauth tables"]
        ai_repo["fa:fa-database ai_repo_impl<br/>sessions/messages/traces"]
        mkt_repo["fa:fa-database market_repo_impl<br/>price_history/quotes"]
        tx_repo["fa:fa-database tx_repo_impl<br/>transactions/transfers"]
        asset_repo["fa:fa-database asset_repo_impl"]
        port_repo["fa:fa-database portfolio_repo_impl"]
        cf_repo["fa:fa-database cashflow_repo_impl"]
    end

    subgraph core["fa:fa-cogs Financial Core + Ledger Engine (v1.2)"]
        fin["fa:fa-calculator Financial Core<br/>decimal_t (128-bit)<br/>money_t / quantity_t / price_t<br/>currency_t / rate_t / percentage_t"]
        led["fa:fa-balance-scale Ledger Engine<br/>ledger_apply_tx<br/>ledger_reverse_tx<br/>ledger_rebuild_*<br/>pure math operators"]
    end

    subgraph common["fa:fa-wrench Common"]
        db["fa:fa-database db (连接池)"]
        jwt["fa:fa-key jwt (HS256)"]
        types["fa:fa-tags tx_types (注册表)"]
        resp["fa:fa-reply response (信封)"]
        balance["fa:fa-balance-scale balance (符号翻转)"]
    end

    subgraph mw["fa:fa-shield-alt Middlewares"]
        jwt_mw["fa:fa-lock JWT"]
        csrf_mw["fa:fa-shield-alt CSRF"]
        cors_mw["fa:fa-globe CORS"]
        rl_mw["fa:fa-traffic-light Rate Limit"]
        sh_mw["fa:fa-hard-hat Security Headers"]
    end

    subgraph ext["fa:fa-cloud 外部"]
        llm["LLM Provider"]
        quotes["Quote Sources"]
    end

    db_init --> routes
    auth_init --> ai_init
    ai_init --> market_start
    market_start --> routes
    routes --> ctrl_new
    ctrl_new --> app
    app --> domain
    app --> core
    app --> common
    domain --> infra
    infra --> db
    core --> db
    common --> db
    ai_uc -->|"SSE"| llm
    mkt_uc --> quotes
```

### 2.3 分

**Domain Layer (`backend/src/domain/*`):**
- **纯业务层**: 零 HTTP / 零 JSON / 零 DB 依赖,入参出参仅允许领域实体与标量值
- 每个域三个文件: `entity.h` (聚合根定义)、`repository.h` (仓储契约)、`rules.h/.c` (业务规则函数)
- 领域实体命名: `mf_<域>_<实体>_t` (如 `mf_transaction_t`, `mf_asset_t`, `mf_user_t`)
- 业务规则函数命名: `mf_<域>_rule_<动作>()` (如 `mf_auth_rule_validate_username()`, `mf_ai_rule_validate_session_title()`)
- 仓储契约接口命名: `mf_<域>_repo_<动作>()` (如 `mf_tx_repo_find_by_id()`)

**Application Layer (`backend/src/application/*`):**
- **用例编排层**: 每个域一个 Use Case 模块,每个用例暴露一个 `*_usecase_<action>()` 函数
- 模式: 接收 `pool` (DB 连接池) + `cmd` (命令对象) + 输出 `out_data` / `out_res` (结果结构体)
- 编排流程: 调用 Domain Rules 校验 → 调用 Ledger Engine / Financial Core 计算 → 调用 Infrastructure Repo 持久化
- 命令对象命名: `<domain>_cmd_t` (如 `register_user_cmd_t`, `create_tx_cmd_t`)
- 结果类型命名: `<domain>_usecase_result_t`

**Infrastructure Layer (`backend/src/infrastructure/repositories/`):**
- 实现 Domain Repository 契约;内部调用 `csilk_db_query_param_json()` 执行参数化 SQL
- 负责 JSON ↔ 领域实体转换 (解析 `csilk_json_t*` 为 `mf_*_t`)
- 严格遵循 csilk JSON 对象所有权模型与 DB 驱动层 String 标量约定
- 命名: `<domain>_repo_impl.c/h` (如 `transaction_repo_impl.c`, `auth_repo_impl.c`)

#### 2.1.1 csilk JSON 对象所有权模型与 DB 驱动层 String 标量约定 (STRICT)

`csilk_json_t` 的对象生命周期与所有权具有三条核心隐式约定（详见 `deps/csilk/src/drivers/db/db.c:122`）：

1. **DB 驱动层统一序列化为 String 标量**：
   - `csilk_db_query_param_json` / `csilk_db_query_json_locked` 会将数据库查询结果集中的**所有列值无差别序列化为 `csilk_json_string_new` 字符串标量**，不进行任何底层字段类型推断。
   - **数值与布尔**：必须通过 `common/db.h` 中的 `db_get_num()`、`db_get_int()`、`db_get_bool()`、`db_get_decimal()` 解析；**严禁**直接调用 `csilk_json_get_number()`（对字符串节点永远返回 `0.0`）。
   - **嵌套 JSON 列**（如 `tags`、`config_json`、`metadata`）：在 DB 返回的 JSON 行对象中是**未解析的 JSON 转义字符串标量**，绝非 JSON 数组或对象。向前端或上层交付前（如 `mf_format_expense_rows_with_tags`），必须显式执行一次 `csilk_json_parse()` 将字符串反序列化为真正的 `csilk_json_array/object`，并挂载回结果集。

2. **所有权转移（Ownership Transfer）**：
   - 将子对象/数组挂载到父节点（如 `csilk_json_array_append(arr, item)`、`csilk_json_add_object(parent, key, child)`）会**转移所有权**。父节点销毁时会级联 `csilk_json_free` 释放其所有子节点。挂载后严禁对子节点单独调用 `csilk_json_free`（会导致 Double-Free 崩溃）。

3. **视图借用 vs 跨文档深拷贝（View vs Deep-Copy）**：
   - `csilk_json_get(obj, key)` 与 `csilk_json_array_get(arr, idx)` 返回的是**借用指针（Borrowed View）**，生命周期与宿主文档绑定，禁止单独释放。
   - 若需将借用指针挂载到另一个独立的 JSON 文档中，**必须先通过 `csilk_json_copy()` 进行跨文档 Deep-Copy**。禁止跨文档直接指针挂载，否则原文档释放后立即引发 Use-After-Free (UAF)。

**Financial Core (`backend/src/core/financial/`):** 纯 C 数学引擎,零副作用,可在无任何 DB/HTTP 依赖下独立运行、单测。

| 类型 | 描述 |
|------|------|
| `decimal_t` | **128 位定点十进制数**,真实值 = `mantissa × 10^(-scale)`,scale ∈ [0,18],在定点核心内消除 IEEE 754 误差 |
| `currency_t` | ISO 4217 货币模型,预定义 `CURRENCY_CNY/USD/EUR/BTC/ETH/USDT` 等,含精度信息 |
| `money_t` | 绑定 `currency_t` 的金额类型,算术运算强制跨币种安全校验 |
| `price_t` / `quantity_t` | 价格与份额强类型(非裸 double,杜绝误用) |
| `rate_t` / `percentage_t` | 汇率与收益率类型,内置单位验证 |

**Ledger Engine (`backend/src/core/ledger/`):** 事件溯源账本,所有金融操作通过 `ledger_tx_t` 事件对象驱动,支持原子 apply/reverse 及全局 rebuild。

| 接口 | 描述 |
|------|------|
| `ledger_apply_tx(pool, tx)` | 原子执行交易事件(更新持仓、资金账户、手续费子行、审计日志) |
| `ledger_reverse_tx(pool, user_id, tx_id)` | 逆向回滚已生效交易 |
| `ledger_apply_expense` / `ledger_reverse_expense` | 日常收支原子操作 |
| `ledger_apply_transfer` / `ledger_reverse_transfer` | 跨资产转账原子操作 |
| `ledger_rebuild_position(pool, user_id, asset_id, out_state)` | 按时间顺序重放持仓交易,物化最终状态(用于对账);V020 起从最近检查点快照增量推进 |
| `ledger_rebuild_account(pool, user_id, asset_id, out_state)` | 按时间顺序重放账户流水,物化最终余额;检查点加速 |
| `ledger_rebuild_portfolio(pool, user_id)` | 全局重算(保证 `original state == rebuild state`) |
| `ledger_snapshot_invalidate_from(repo_impl)` | 回溯改账后按 (user, asset, from_date) 级联失效下游检查点快照 |
| `ledger_calc_buy_position` / `ledger_calc_sell_position` | 纯数学算子,计算加仓/减仓后的份额与成本基础 |

**AI Subsystem (`backend/src/services/ai/`) — 七层流水线:**

```
Model (请求/响应) → Policy (五级风控) → Runtime (会话/循环)
       → Tools (Schema验证→权限→风险→确认→执行→审计→追踪)
       → Trace (Span/导出器) → Workflow (DAG Graph/Executor)
```

| 子模块 | 职责 |
|--------|------|
| `model/` | `ProviderRequest`, `ProviderResponse`, `Model`, `Provider` (4 文件) |
| `policy/` | 五级风险评估: `Permission`(权限) → `Risk`(风险级别) → `Confirmation`(二次确认草案) → `Audit`(审计) → `Policy`(综合决策) |
| `runtime/` | AI 运行时: `Session`(会话上下文) + `Loop`(多轮对话循环) + `Context`(执行上下文) + `Runtime`(生命周期管理) |
| `tools/` | 工具调度七步流水线: Schema 校验 → 权限检查 → 风险评定 → 确认草案 → 业务执行 → 事务控制 → 审计追踪 |
| `trace/` | 调用追踪: `Span`(单个操作耗时) + `Exporter`(写入 `ai_traces` 表) + `Trace`(汇总统计) |
| `workflow/` | DAG 工作流: `Graph`(节点定义) + `Node`(单个步骤) + `Context`(工作流上下文) + `Engine`(注册/查找) + `Executor`(执行) |
| `workflows/` | 13 个注册财务工作流（12 个实现文件 + `cashflow_forecast_common.c`）：月末复盘、组合再平衡、消费决策、发薪分配、预算守卫、异常检测、订阅审计、应急基金、目标追踪、债务清偿、现金流预测、账单日历、健康体检 |

**依赖方向硬约束:**

| 调用方 | 可调用 | 不可调用 |
|--------|--------|----------|
| `main.c` | common, interfaces (routes), core | application, domain, infrastructure |
| `interfaces/http/controllers/*` | application/*, common, dtos | domain, infrastructure, csilk HTTP 头(除 ctx) |
| `application/*` | domain/*, core/*, common, infrastructure/* | interfaces, controllers |
| `domain/*` | 无 (纯 C, 只引用 core/financial) | application, infrastructure, HTTP, DB |
| `infrastructure/repositories/*` | `common/db.h`, `domain/*` (契约), `core/financial/*` | controllers, HTTP 头 |
| `services/*` (AI/reporting) | infrastructure/repositories/*, common, core | interfaces |
| `core/financial/*` | 无 (纯 C 数学) | 任何外部层 |
| `core/ledger/*` | `common/db.h`, `core/financial/*` | controllers, HTTP 头 |
| `common/*` | csilk, 彼此 | controllers, services |

**关键不变量:**
- C23 标准 (`-std=c23`),GCC 14,CMake 3.16+ (使用 Unix Makefiles,**禁用 Ninja** — csilk 曾存在 stale-dependency bug)
- 所有响应: HTTP 200 + JSON 信封 `{code, message, data}`,通过 `common/response.h` 的 `respond_*` 系列构造
- 错误码语义: `0` OK,`1001` Unauthorized,`1002` Bad Request,`1003` Not Found,`1004` Conflict/Forbidden
- Domain 层**严禁**引入 `csilk`,`json`,`db` 等外部头文件;仓储契约仅接受 `void* db_pool` 裸指针

---

## 3. 数据模型 (Schema Overview)

### 3.1 总

Minefolio 数据模型围绕**"资产 (Asset) — 交易 (Transaction) — 余额联动"**三核心组织,辅以**账户 (Account) 分组容器与账户/字段 RBAC (`V017`/`V031`)**、分类树、标签、多账本与成员、**持仓批次 (`V021`)**、行情与外汇历史、**账本检查点快照 (`V020`)**、AI 会话/消息/追踪/技能/财经早报、IM 绑定、调度中心与异步后台任务 (`V033`)、幂等导入/对账/同步与再平衡扩展 (`V051`–`V058`)、**周期账单与贷款分期摊还 (`V059`)** 以及**行情源配置与健康统计 (`V060`)、导入规则 v2 (`V061`)、交易标签关联 (`V062`)、预算周期与告警增强 (`V064`)、移动端生物识别刷新令牌 (`V065`)、账本/资产/流水/汇率复合索引 (`V066`)** 共 **63 张业务表**（57 张全量基线表 + `V060`–`V065` 新增 6 张增量表，跨 `V001`~`V066` 共 65 组迁移脚本，跳过 `V063`）。SQLite 与 PostgreSQL 两套 schema 语义对齐,迁移在启动时由 csilk 迁移引擎应用。**Ledger Engine** 作为账本事件溯源引擎,所有交易通过 `ledger_tx_t` 事件对象驱动,支持原子 apply/reverse 及 `ledger_rebuild_*` 重算——V020 起重建从最近有效检查点快照增量推进,回溯改账自动级联失效下游快照。**余额方向**在 `common/balance.c` 集中处理:对 `loan / credit_card / other_liability` 类资产符号翻转,使 net worth 计算永远 `assets - liabilities` 正确。

### 3.2 图

```mermaid
%%{init: {
  'theme': 'base',
  'themeVariables': {
    'background': '#2E3440','primaryColor': '#81A1C1','primaryBorderColor': '#4C566A',
    'primaryTextColor': '#ECEFF4','secondaryColor': '#3B4252','secondaryBorderColor': '#434C5E',
    'secondaryTextColor': '#D8DEE9','lineColor': '#81A1C1','textColor': '#ECEFF4',
    'mainBkg': '#3B4252','nodeBorder': '#4C566A','clusterBkg': '#2E3440',
    'clusterBorder': '#4C566A','titleColor': '#ECEFF4','edgeLabelBackground': '#3B4252',
    'nodeTextColor': '#ECEFF4'
  },
  'flowchart': {'htmlLabels': true, 'curve': 'basis'}
}}%%
erDiagram
    USERS ||--o{ LEDGERS : "owns"
    USERS ||--o{ LEDGER_MEMBERS : "joins"
    LEDGERS ||--o{ LEDGER_MEMBERS : "has"
    USERS ||--o{ CATEGORIES : "owns"
    USERS ||--o{ ACCOUNTS : "owns"
    LEDGERS ||--o{ ACCOUNTS : "scopes"
    USERS ||--o{ ASSETS : "owns"
    CATEGORIES ||--o{ ASSETS : "classifies"
    ACCOUNTS ||--o{ ASSETS : "groups (RESTRICT)"
    USERS ||--o{ TRANSACTIONS : "creates"
    ASSETS ||--o{ TRANSACTIONS : "debits/credits"
    ASSETS ||--o{ TRANSACTIONS : "linked (transfer)"
    TRANSACTIONS ||--o{ TRANSACTIONS : "parent_tx_id (fee child)"
    USERS ||--o{ TRANSFERS : "creates"
    ASSETS ||--o{ TRANSFERS : "from/to"
    USERS ||--o{ DAILY_EXPENSES : "creates"
    DAILY_EXPENSES ||--o{ EXPENSE_TAGS : "tagged"
    TAGS ||--o{ EXPENSE_TAGS : "applied"
    USERS ||--o{ TAGS : "owns"
    ASSETS ||--o{ ASSET_PRICE_HISTORY : "tracks"
    ASSETS ||--o{ ASSET_BALANCE_LOGS : "audit"
    USERS ||--o{ AI_SESSIONS : "owns"
    AI_SESSIONS ||--o{ AI_MESSAGES : "contains"
    USERS ||--o{ AI_TRACES : "logs"
    USERS ||--o{ DCA_PLANS : "creates"
    DCA_PLANS ||--o{ DCA_EXECUTIONS : "executes"
    USERS ||--o{ CASHFLOW_SCHEDULES : "owns"
    USERS ||--o{ CATEGORY_SEED_STATE : "seeded once"
    USERS ||--o{ AI_SETTINGS : "singleton"
```

### 3.3 分

**核心域 (Core Domain):**

| 表 | 关键字段 | 说明 |
|----|----------|------|
| `users` | `id`, `username` UNIQUE, `password` (RSA-OAEP 加密), `token_version`, `totp_*` | 密码经 RSA-OAEP 加密落盘;TOTP/备份码可选 |
| `categories` | `user_id`, `name`, `parent_id` (树), `type ∈ {asset,income,expense,transaction}`, `asset_type` | 11 种 `asset_type` 决定 balance 符号翻转策略 |
| `accounts` (V017) | `user_id`, `ledger_id`, `name` (UNIQUE per user+ledger), `institution ∈ {bank_card,platform,broker,fund_platform,cash_wallet,other}`, `account_no`, `sort_order`, `archived` | 资产分组纯容器,不记余额;小计由子资产 `SUM(current_value)` 派生;迁移按 (user, ledger) 回填「默认账户」 |
| `assets` | `user_id`, `category_id`, `account_id` (V017, REFERENCES accounts ON DELETE RESTRICT), `name`, `symbol`, `current_value`, `quantity`, `cost_basis`, `net_value`, `currency` | 持仓资产,`quantity/cost_basis` 联动更新;`account_id<=0` 创建时兜底到账本默认账户 |
| `transactions` | `user_id`, `asset_id`, `linked_asset_id`, `source_type`, `transaction_type`, `direction`, `amount`, `quantity`, `price_per_unit`, `fee`, `parent_tx_id`, `fx_rate_to_cny` (V020, DEFAULT 1.0), `transaction_date` | 统一交易表,`parent_tx_id` 链接手续费子行(级联删除);`fx_rate_to_cny` 落库时固化 Point-in-Time 历史汇率 |
| `transfers` | `from_asset_id`, `to_asset_id`, `amount`, `transfer_date`, `from_tx_id`, `to_tx_id` | 跨资产转账, V014 显式外键关联 transactions 表以实现确定性双向删除 |
| `daily_expenses` | `category_id`, `asset_id`, `expense_type ∈ {expense,income}`, `amount`, `expense_date` | 日常收支快速记录 |
| `tags` + `expense_tags` | 多对多关联,`tags` 按 `UNIQUE(user_id, name)` 去重 | 给 daily_expense 打标签;注册/登录/标签查询时按 `tag_seed_state.seed_version` 幂等种入 20 个内置默认标签 (V041/V042),老用户仅增量补种 v2 新增标签,不重建已删除/改名的旧标签 |

**辅助域 (Auxiliary Domain):**

| 表 | 用途 |
|----|------|
| `asset_price_history` | 历史行情 (`UNIQUE(asset_id, price_date)`) |
| `market_indices` | 全球主要大盘指数日内与历史走势快照 (`V013`) |
| `asset_balance_logs` | 余额变更审计,只增不删,无外键到 assets(删资产后日志保留) |
| `category_seed_state` | 标记新用户默认分类已种入,幂等 |
| `tag_seed_state` (V041/V042) | 按用户追踪默认标签已种入的 `seed_version`,支持幂等懒种子(注册/登录/标签查询)与版本增量补种(不重建用户已删除的旧标签) |
| `ledgers` + `ledger_members` | 账本空间,支持 owner/editor/viewer 三角色 + 邀请码 |
| `dca_plans` + `dca_executions` | 定投计划与待执行/已执行记录 |
| `cashflow_schedules` | 周期性被动现金流(分红/利息/房租/到期) |
| `ai_sessions` + `ai_messages` | AI 对话历史 |
| `ai_traces` | AI 调用的完整快照(provider/model/prompt/tokens/cost/latency),用于调试与优化 |
| `ai_settings` | singleton (id=1),AI provider 配置持久化 |
| `ai_consumed_nonces` (V019) | 已消费确认令牌 Nonce 台账,重放防护跨重启生效 |
| `ledger_snapshots` (V020) | 账本检查点快照,按 (user, asset, snapshot_date) 存持仓/成本/余额,支撑增量重建 |
| `transaction_lots` (V021) | 投资持仓交易批次（FIFO 成本核减与剩余份额台账） |
| `ai_skills` (V022) | Agent Skills 技能库定义（L1-L3 执行模式、Markdown 同步与启停状态） |
| `market_news_digests` + `ai_news_reports` (V024/V028) | Market Pulse 财经早报缓存与按账本/用户隔离的持仓解析报告 |
| `im_bot_bindings` / `im_bot_instances` / `im_pending_actions` (V027/V035/V039/V067) | QQ / WeChat 绑定权限档（`readonly`/`query+confirm`）、iLink 实例状态与统一待确认记账草案队列（含 `platform`、`source`、`status`、`ledger_id`、`summary_json`） |
| `scheduled_jobs` + `user_notification_channels` + `job_run_logs` (V029/V030) | 调度中心任务、微信/Webhook 推送通道与执行审计日志 |
| `account_permissions` (V031) | 共享账本下账户级可见性与字段脱敏（`mask_balance`/`mask_account_no`）授权表 |
| `async_tasks` (V033) | 异步后台任务表（行情批量同步、备份、重算、OCR、导入等进度追踪与取消） |
| `import_rules` / `exchange_rates` / `exchange_rate_history` | 智能记账规则与外汇汇率历史快照（含 V026 手动锁定标志） |

**索引策略:**

```sql
-- 高频查询路径
CREATE INDEX idx_price_history_asset_date ON asset_price_history(asset_id, price_date DESC);
CREATE INDEX idx_daily_expenses_date ON daily_expenses(expense_date);
CREATE INDEX idx_categories_user_parent ON categories(user_id, parent_id);
CREATE INDEX idx_ai_messages_session ON ai_messages(session_id, created_at);
CREATE INDEX idx_ai_traces_user ON ai_traces(user_id, created_at);
CREATE INDEX idx_dca_exec_user_pending ON dca_executions(user_id, status);
CREATE UNIQUE INDEX idx_dca_exec_plan_period ON dca_executions(plan_id, period_date);
CREATE INDEX idx_ledger_members_user ON ledger_members(user_id);
CREATE INDEX idx_ledger_snapshots_user_asset_date ON ledger_snapshots(user_id, asset_id, snapshot_date DESC);
```

**约束:** 外键 `ON DELETE CASCADE` 用于所有权终结时强清理;`ON DELETE RESTRICT` 用于业务完整性(防止误删有交易的资产);`parent_tx_id` 级联删除保证手续费子行不留孤儿。

---

## 4. 关键数据流 (Critical Data Flows)

### 4.1 交易写入 (Transaction Write — Application Layer)

#### 4.1.1 总

一次交易涉及**7 步原子写入**,经 Application → Domain → Ledger Engine 三层:用例校验 → 领域规则校验 → Ledger 原子执行 → 审计日志。整个流程在 Ledger Engine 内部用 `BEGIN TRANSACTION / COMMIT / ROLLBACK` 包裹,失败统一回滚保证不变量。`ledger_rebuild_*` 接口提供从零重放所有事件以物化最终状态的审计能力。

#### 4.1.2 图

```mermaid
%%{init: {
  'theme': 'base',
  'themeVariables': {
    'background': '#2E3440','primaryColor': '#81A1C1','primaryBorderColor': '#4C566A',
    'primaryTextColor': '#ECEFF4','secondaryColor': '#3B4252','secondaryBorderColor': '#434C5E',
    'secondaryTextColor': '#D8DEE9','lineColor': '#81A1C1','textColor': '#ECEFF4',
    'mainBkg': '#3B4252','nodeBorder': '#4C566A','clusterBkg': '#2E3440',
    'clusterBorder': '#4C566A','titleColor': '#ECEFF4','edgeLabelBackground': '#3B4252',
    'nodeTextColor': '#ECEFF4'
  },
  'flowchart': {'htmlLabels': true, 'curve': 'basis'}
}}%%
sequenceDiagram
    autonumber
    participant U as User
    participant V as Vue Component
    participant H as http.ts (axios+JWT+CSRF)
    participant IC as interfaces/http/tx_controller
    participant AU as tx_usecase_create (application)
    participant DR as mf_tx_rule_* (domain rules)
    participant LE as Ledger Engine<br/>(ledger_apply_tx)
    participant TR as transaction_repo_impl (infra)
    participant FL as Financial Core<br/>(decimal_t/money_t)
    participant DB as SQLite/PG

    U->>V: 填写交易表单 (含 fee)
    V->>H: POST /api/transactions
    H->>IC: HTTP/1.1 + Bearer + X-CSRF-Token
    IC->>IC: ctx_user_id() 解析 JWT + 参数绑定
    IC->>AU: tx_usecase_create(pool, cmd, &res)
    AU->>DR: mf_tx_rule_validate(cmd)  // 字段合法性校验
    DR-->>AU: 0 (pass)
    AU->>LE: ledger_apply_tx(pool, ledger_tx_t)
    LE->>FL: money_add(prev_cost, buy_amount, &new_cost)  // 128-bit 精确计算
    LE->>TR: tx_repo_save(pool, domain_tx)  // INSERT parent
    TR->>DB: BEGIN TRANSACTION
    TR->>DB: INSERT transactions (parent row)
    DB-->>TR: parent_id
    TR-->>LE: parent_id (filled into tx->id)
    LE->>FL: ledger_calc_buy_position(prev_qty, prev_cost, buy_qty, buy_price, buy_fee)
    FL-->>LE: new_qty, new_cost_basis (decimal_t, zero rounding error)
    LE->>DB: UPDATE assets SET quantity/cost_basis/net_value
    LE->>TR: balance_log_insert(pool, asset_id, user_id, delta, ...)
    TR->>DB: INSERT asset_balance_logs
    alt fee > 0
        LE->>TR: tx_repo_save_fee_child(pool, child_tx)
        TR->>DB: INSERT transactions (fee child row, parent_tx_id)
        LE->>FL: balance_apply_delta_m(funding_asset, -fee)
        FL-->>LE: result
        LE->>DB: UPDATE assets
    end
    LE->>DB: COMMIT
    LE-->>AU: 0 (success)
    AU-->>IC: {code:0, data:{id, ...}}
    IC->>H: respond_ok()
    H-->>V: Promise<{code:0, data}>
    V-->>U: 列表刷新 + 余额更新
```

#### 4.1.3 分

- **失败语义**: 任意一步失败 MUST `ROLLBACK` 后再返回错误,**禁止**部分提交
- **Point-in-Time 汇率固化 (V020)**: `tx_usecase_create/update` 在 scope 内执行 `UPDATE transactions SET fx_rate_to_cny = ? WHERE id = ? AND user_id = ?`（汇率取自 `exchange_rate_get_historical_or_latest()`）；写回失败 MUST 回滚整个 scope
- **检查点失效 (V020)**: 回溯日期交易写入/更新/删除后 MUST 调用 `ledger_snapshot_invalidate_from()` 级联失效该资产下游快照,下次读取从上一个有效检查点重建
- **费用子行删除**: 删交易时 MUST 先 `tx_repo_find_fee_children()` 查子行 → 反向 `balance_apply_delta_m()` → `tx_repo_delete_fee_children()` → 再删 parent
- **投资↔非投资类型切换**: 修改交易时 MUST 先回滚旧持仓的 position+balance,再按新类型应用(Ledger Engine 内部处理)
- **符号翻转**: `balance_apply_delta_m()` 对 `loan / credit_card / other_liability` 资产自动取反
- **对账能力**: `ledger_rebuild_*` 系列接口可在任何时刻从零重放所有事件,物化最终状态;对账结果 MUST 与当前 DB 一致 (`rebuild_state == persisted_state`)
- **类型安全**: 所有金额运算使用 `money_t` + `price_t` + `quantity_t` 强类型,禁止裸 double 算术

### 4.2 统一 AI Runtime 与流式对话 (Unified AI Runtime & Streaming)

#### 4.2.1 总

AI 对话与智能分析是 Minefolio 最核心的智能场景。系统基于**统一 AI Runtime 架构**（`backend/src/services/ai/runtime/`），彻底将 HTTP Controllers、Workflow 执行器与底层 LLM 调用解耦。所有对话与工作流执行统一走 Runtime 状态机，严格实行：
1. **上下文与记忆装配**：通过 `ai_memory_build_messages()` 构建滑动窗口历史，强制钉住系统提示词（System Prompt），保证长会话中不超出模型上下文；
2. **预算与防死循环约束**：在每轮（Turn）和每次工具执行前执行配额校验（迭代上限、超时、Token/Tool/Cost 预算及协作式取消）；
3. **安全风控管线**：工具调用必经 Policy 引擎的五级风险评估（NORMAL/WARNING/HIGH/CRITICAL/FATAL）与带 Nonce 防重放的二次确认机制；
4. **两层前端渲染缓冲**：HTTP 层返回 `text/event-stream`，**第一层** SmoothStreamWriter 在 store 中按 60fps RAF 节奏从缓冲区平滑抽字；**第二层** `ChatMessageContent` 对尾部未闭合文本纯文本插值渲染，仅对已闭合 markdown/mermaid 段落全量解析。

#### 4.2.2 图 (Agent Loop & Streaming Sequence)

```mermaid
%%{init: {
  'theme': 'base',
  'themeVariables': {
    'background': '#2E3440','primaryColor': '#81A1C1','primaryBorderColor': '#4C566A',
    'primaryTextColor': '#ECEFF4','secondaryColor': '#3B4252','secondaryBorderColor': '#434C5E',
    'secondaryTextColor': '#D8DEE9','lineColor': '#81A1C1','textColor': '#ECEFF4',
    'mainBkg': '#3B4252','nodeBorder': '#4C566A','clusterBkg': '#2E3440',
    'clusterBorder': '#4C566A','titleColor': '#ECEFF4','edgeLabelBackground': '#3B4252',
    'nodeTextColor': '#ECEFF4'
  },
  'flowchart': {'htmlLabels': true, 'curve': 'basis'}
}}%%
sequenceDiagram
    autonumber
    participant U as User
    participant V as Chat.vue
    participant ST as Pinia chat store
    participant W as SmoothStreamWriter
    participant API as api/ai.ts (chatStream)
    participant IC as ai_controller / ai_service
    participant RT as Unified AI Runtime (Agent Loop)
    participant MEM as Memory Manager
    participant LIM as Limits & Budgets
    participant LLM as LLM Provider (DeepSeek/OpenAI)
    participant POL as Policy Engine (5-Tier Risk)
    participant TTL as Tool Registry & Dispatcher
    participant TRC as Trace Exporter

    U->>V: 输入 + Enter
    V->>ST: sendMessage(text)
    ST->>ST: push user msg + empty assistant msg
    ST->>API: chatStream({content, ...}, AbortSignal)
    API->>IC: POST /api/ai/chat (fetch + ReadableStream)
    IC->>RT: ai_runtime_execute_stream(pool, ctx, stream_cb, user_data)
    RT->>MEM: ai_memory_build_messages(ctx->session_id, token_budget)
    Note over MEM: 保留系统提示词 + 截断历史滑动窗口
    loop Agent Execution Loop (max_iterations)
        RT->>LIM: ai_runtime_limits_check_pre_turn(stats, limits)
        alt 超时 / 迭代耗尽 / Token超限 / 已取消
            LIM-->>RT: AI_RUNTIME_ERR_* (终止循环)
        end
        RT->>LLM: ai_model_chat_stream(model_cfg, messages, tools)
        loop Token-by-Token SSE
            LLM-->>RT: SSE Delta Chunk
            RT-->>IC: stream_cb(SSE_EVENT_DELTA, chunk)
            IC-->>API: event: delta\ndata: {"content":"x"}
            API-->>ST: yield {type:'delta', content:'x'}
            ST->>W: writer.push('x')
            W->>ST: RAF tick -> target.content += slice
            ST-->>V: watcher 响应式更新
            V->>V: 尾部 plain text 插值渲染 (无 DOM 重解析)
        end
        alt Tool Call Detected in Response
            RT->>LIM: ai_runtime_limits_check_tool_budget(stats, limits)
            RT->>POL: ai_policy_evaluate(user_id, session_id, tool_name, args)
            alt 风险拦截或需要二次确认
                POL-->>RT: {allowed: false, confirmation_token: ...}
                RT-->>IC: stream_cb(SSE_EVENT_DELTA, confirmation_prompt)
            else 允许执行
                RT->>TTL: ai_tool_dispatch_parsed(pool, tool_name, args)
                TTL-->>RT: tool_result (JSON)
                RT->>TRC: ai_trace_record_tool_span(trace_ctx, span_data)
                RT->>RT: ctx_append_tool_message(tool_result)
                Note over RT: 继续下一轮循环 (Continue Loop)
            end
        else Final Text Response
            RT->>TRC: ai_trace_finish(trace_ctx)
            RT-->>IC: stream_cb(SSE_EVENT_DONE, NULL)
        end
    end
    IC-->>API: event: done
    API-->>ST: yield {type:'done'}
    ST->>W: await writer.finish() (drain buf)
    V->>V: isStreaming=false -> marked.parse + DOMPurify 一次性闭合高亮
```

#### 4.2.3 分 (Breakdown)

**1. AI Runtime 8 大核心子系统**

| 子系统 | 目录 | 职责说明 |
|---|---|---|
| **Session** | `services/ai/runtime/session.h` | 会话元数据持久化、自动标题提取（30字限长截断）、历史消息分页拉取 |
| **Context** | `services/ai/runtime/context.h` | 统一运行容器 `ai_runtime_context_t`：集成 user_id、session_id、messages、tools、permissions、limits、stats 与 trace 上下文 |
| **Model** | `services/ai/model/` | 多模型抽象（DeepSeek / OpenAI 兼容）、请求提示词组织、Token 估算与费率成本计量 |
| **Tool** | `services/ai/tools/` | 统一工具注册表、JSON Schema 自动校验、无状态网络工具并发并行调度（Parallel Dispatch）、类型安全入参解析，工具绝不直接调用 LLM |
| **Workflow** | `services/ai/workflow/` | Universal DAG 图调度、拓扑排序、节点状态机迁移、确定性前置节点显式错误传播与熔断，调用统一 Runtime 完成报告生成 |
| **Policy** | `services/ai/policy/` | 五级金融风控（READ_ONLY 至 CRITICAL）、带 Nonce 防重放 HMAC 确认令牌、敏感字段脱敏审计 |
| **Trace** | `services/ai/trace/` | OpenTelemetry 兼容 Span 追踪、网络与工具执行延迟分析、Token/Cost 统计导出至 `ai_traces` |
| **Memory** | `services/ai/memory/` | 上下文记忆管理：系统提示词永久置顶、滑动窗口历史消息截断、2-Worker 异步常驻摘要线程池与 64 槽 LRU 暂存队列 |

**2. 运行时预算与限制 (Limits & Budgets)**

Runtime 内部严格实行主动防御与硬约束（由 `ai_runtime_limits_default()` 初始化，调用方按场景收紧），防止由于模型幻觉或工具递归引发的死循环和费用失控：

```c
typedef struct {
    int     max_iterations; // 最大循环轮数（默认 10）
    int64_t timeout_ms;     // 最大执行耗时毫秒数（默认 0，不限；调用方显式设定）
    int     token_budget;   // 最大累计 Token 预算（默认 32,768）
    int     tool_budget;    // 最大累计工具执行次数（默认 15）
    double  cost_budget;    // 最大累计费用预算（默认 0.0，不限；调用方按场景设定）
} ai_runtime_limits_t;
// 协作式中断信号通过 ai_runtime_context_t.cancel_token (volatile bool*) 传入
```

* `ai_runtime_limits_check_pre_turn()`：每轮模型调用前比对已用时间、迭代轮数与 Token 累计消耗。
* `ai_runtime_limits_check_tool_budget()`：模型返回 tool_calls 后，检查工具累计调用次数与预算配额。

**3. 结构化错误分类 (Error Taxonomy)**

Runtime 严格区分故障来源，绝不笼统返回通用 500 异常：

| 错误代码 | 枚举常量 | 触发场景 |
|---|---|---|
| `0` | `AI_RUNTIME_ERR_OK` | 正常执行结束 |
| `1001` | `AI_RUNTIME_ERR_MODEL` | 模型提供商网络故障、HTTP 非200、SSE 协议格式错乱 |
| `1002` | `AI_RUNTIME_ERR_TOOL` | 工具执行异常、参数不匹配、SQL 事务回滚 |
| `1003` | `AI_RUNTIME_ERR_POLICY` | 权限不足、五级风控拦截、二次确认签名失效或 Nonce 重放 |
| `1004` | `AI_RUNTIME_ERR_TIMEOUT` | 总执行时间超过 `timeout_ms` 预算上限或达到最大迭代轮数 |
| `1005` | `AI_RUNTIME_ERR_CONTEXT_OVERFLOW` | 消息上下文 Token 超过 `token_budget` 配额 |
| `1006` | `AI_RUNTIME_ERR_VALIDATION` | 入参格式错误、必填上下文缺失、参数合法性校验失败 |
| `1007` | `AI_RUNTIME_ERR_CANCELLED` | 外部 `cancel_token` 激活（用户取消或客户端连接关闭） |

**4. 为什么前端需要两层渲染缓冲?**

| 阶段 | 核心问题 | 解决手段 |
|---|---|---|
| **网络至 UI** | SSE-over-TCP 到达是**突发**的（单个网络数据包可包含 50+ 字符），直连 UI 会出现机械卡顿 | `SmoothStreamWriter` 按 60fps RAF 从 buffer 抽 1~4 字符渐进推进 |
| **DOM 渲染** | 每收到字符如果都执行 `marked.parse` 与 `v-html`渲染，将造成严重的 DOM 节点频繁重排重绘 | 尾部 plain text 纯文本插值，仅对闭合 Markdown/Code/Mermaid 段落进行高亮与富文本渲染 |

- **异步事件循环卸载（SSE Async Worker Pool）**：`POST /api/ai/chat` 与 `POST /api/ai/workflows/run` 经 `common/sse_async.{h,c}` 卸载到独立 AI SSE 工作线程池（`MINEFOLIO_AI_SSE_WORKERS`，默认 8），worker 通过 `csilk_ctx_acquire_async()` 锁定连接租约，每帧 SSE chunk / keepalive / end 经背压门控（256 帧高水位、`pthread_cond_timedwait` 5s 上界）与 `csilk_dispatch()` 序列化回到所属 I/O 事件循环线程写出，并在 `CSILK_HOOK_SERVER_STOP` 时关断调度闸门，既避免阻塞事件循环又保持 `mf_enc_ctx_t::sse_seq` 与 socket 写入单线程安全；

**5. 深度思考推理机制 (Thinking / Reasoning Mode)**

为了原生支持 DeepSeek-R1 / Anthropic Claude / OpenAI o-series 等具备慢思考（Chain-of-Thought）能力的推理模型，AI Runtime 与前端建立了全链路思考流协同协议：
- **SSE 推理 Chunk 分发**：后端模型驱动将 `reasoning_content` 或 `<think>...</think>` 内容提取后，以 `data: {"type": "thinking", "content": "..."}` 独立事件推送到客户端，与正式回复 `type: "delta"` 彻底隔离；
- **思考内容数据库持久化 (V015)**：在 `ai_messages` 表中新增 `thinking_content TEXT` 字段。后端 `loop.c` 实时维护 `thinking_buffer` 并在消息结束时原子持久化，保证历史记录可随时回溯思维链；
- **前端折叠与打字交互**：Pinia `chat.store` 分离维护 `msg.thinking_content`，并在 `ChatMessageContent.vue` 中渲染专属可折叠卡片，带有耗时计时器、脉冲呼吸灯指示器与平滑打字机动画。

**6. 现代化 AI 工作台与布局解耦 (Analysis Panel & Flex Layout)**

- **三栏式弹性工作台**：左侧历史会话列表（可折叠） + 中间主对话流 + 右侧可拖拽宽度调整的 `AnalysisPanel.vue`，实现深度财务分析报告、Mermaid 图表与指标卡片的无缝预览与 Markdown 导出；
- **Full-Bleed 贴边模式**：通过路由 `meta.fullBleed: true`，在 `Layout.vue` 中动态移除外层内边距和滚动条，提供沉浸式 edge-to-edge 体验；
- **输入框与消息流 Flex 解耦**：废弃脆弱的绝对悬浮定位（`position: absolute; bottom: 18px`），采用 Flex 纵向底栏（`flex-shrink: 0`）与内部 `.messages-container`，从根本上杜绝多行输入展开或移动端缩放导致的消息被遮挡缺陷。

### 4.3 行情同步 (Market Scheduler)

#### 4.3.1 总

后台 scheduler 线程定时遍历 `assets` 中有 `symbol` + `quote_source` 的记录,通过多源 `quote_driver` (东方财富/腾讯/Yahoo/Crypto) 拉取最新价,写入 `asset_price_history` 并更新 `assets.last_sync_at` + `current_value`。汇率服务单独维护多币种 → CNY 汇率。失败源自动降级到下一个 driver。

#### 4.3.2 图

```mermaid
%%{init: {
  'theme': 'base',
  'themeVariables': {
    'background': '#2E3440','primaryColor': '#81A1C1','primaryBorderColor': '#4C566A',
    'primaryTextColor': '#ECEFF4','secondaryColor': '#3B4252','secondaryBorderColor': '#434C5E',
    'secondaryTextColor': '#D8DEE9','lineColor': '#81A1C1','textColor': '#ECEFF4',
    'mainBkg': '#3B4252','nodeBorder': '#4C566A','clusterBkg': '#2E3440',
    'clusterBorder': '#4C566A','titleColor': '#ECEFF4','edgeLabelBackground': '#3B4252',
    'nodeTextColor': '#ECEFF4'
  },
  'flowchart': {'htmlLabels': true, 'curve': 'basis'}
}}%%
graph LR
    sched["fa:fa-clock market_scheduler"] -->|"定时 tick"| engine["fa:fa-cogs quote_engine"]
    engine -->|"按 quote_source 路由"| d1["fa:fa-globe-asia driver_eastmoney"]
    engine --> d2["fa:fa-globe-asia driver_tencent"]
    engine --> d3["fa:fa-globe-americas driver_yahoo"]
    engine --> d4["fa:fa-bitcoin driver_crypto"]
    d1 -->|"HTTP GET"| em["fa:fa-cloud 东方财富"]
    d2 -->|"HTTP GET"| tx["fa:fa-cloud 腾讯财经"]
    d3 -->|"HTTP GET"| yh["fa:fa-cloud Yahoo Finance"]
    d4 -->|"HTTP GET"| cg["fa:fa-cloud CoinGecko 等"]
    d1 --> engine
    d2 --> engine
    d3 --> engine
    d4 --> engine
    engine -->|"UPSERT"| ph["fa:fa-database asset_price_history"]
    engine -->|"UPDATE"| assets["fa:fa-database assets.current_value"]
    fx["fa:fa-money-bill-wave exchange_rate_service"] -->|"定时"| engine
    engine -->|"调用 application/usecase"| uc["fa:fa-cogs market_usecase_sync"]
    uc --> infra["fa:fa-hdd market_repo_impl"]
    infra --> db[("fa:fa-database SQLite/PG")]
```

#### 4.3.3 分

- 启动: `main.c` 调用 `market_scheduler_start(pool)` 启动后台线程
- 优雅退出: `market_scheduler_stop()` 等待当前 tick 完成后退出
- 多源失败降级: `quote_engine` 按 driver 优先级链依次尝试,全部失败则跳过本次
- 新架构: market domain 规则 (`domain/market/rules.h`) 负责 quote_source 合法性校验,market application usecase 编排执行流程

---

## 5. 前端架构 (Vue 3 SPA + Mobile)

### 5.1 总

桌面端与移动端**共享 API 层 (`src/api/`)**、**共享 TypeScript 类型 (`src/types/index.ts`)**、**共享组件 (`src/components/`)**;但**路由**、**入口**、**视图集合**分别维护。移动端额外通过 sql.js WASM 维护本地 SQLite 实现完全离线。状态管理统一用 Pinia,UI 库统一用 Element Plus(自动注册 via `unplugin-vue-components`)。

### 5.2 图

```mermaid
%%{init: {
  'theme': 'base',
  'themeVariables': {
    'background': '#2E3440','primaryColor': '#81A1C1','primaryBorderColor': '#4C566A',
    'primaryTextColor': '#ECEFF4','secondaryColor': '#3B4252','secondaryBorderColor': '#434C5E',
    'secondaryTextColor': '#D8DEE9','lineColor': '#81A1C1','textColor': '#ECEFF4',
    'mainBkg': '#3B4252','nodeBorder': '#4C566A','clusterBkg': '#2E3440',
    'clusterBorder': '#4C566A','titleColor': '#ECEFF4','edgeLabelBackground': '#3B4252',
    'nodeTextColor': '#ECEFF4'
  },
  'flowchart': {'htmlLabels': true, 'curve': 'basis'}
}}%%
graph TB
    subgraph shared["fa:fa-cubes 共享层"]
        api["fa:fa-plug api/*.ts<br/>34 个域文件"]
        types["fa:fa-tags types/*.ts"]
        components["fa:fa-th-large components/**/*.vue<br/>149 个组件"]
        stores["fa:fa-boxes stores/<br/>auth, category, chat, copilot, display-settings,<br/>ledger, market, notification, sync, theme (10 Store + helper)"]
        http["fa:fa-globe utils/http.ts<br/>axios + JWT + CSRF"]
    end

    subgraph desktop["fa:fa-desktop 桌面端"]
        d_main["fa:fa-play main.ts"]
        d_router["fa:fa-route router/index.ts"]
        d_views["fa:fa-window-maximize views/<br/>25 个页面"]
    end

    subgraph mobile["fa:fa-mobile-alt 移动端"]
        m_main["fa:fa-play main-mobile.ts"]
        m_router["fa:fa-route router/mobile.ts"]
        m_views["fa:fa-mobile views-mobile/<br/>13 个页面"]
        m_db["fa:fa-database db/<br/>sql.js WASM + schema (12 表)"]
    end

    d_main --> d_router --> d_views
    m_main --> m_router --> m_views
    m_views --> m_db
    d_views --> shared
    m_views --> shared
    stores --> shared
    components --> shared
    http -->|"axios POST/GET"| backend["fa:fa-server 后端 /api/*"]
    m_db -->|"sync 同步"| sync_store["fa:fa-sync stores/sync.ts"]
    sync_store --> backend
```

### 5.3 分

**API 层 (`src/api/*`):**
- 每个域一个文件(`ai.ts`, `assets.ts`, `transactions.ts` 等)
- 严格禁止在 Vue 组件中直接调用 `fetch` / `axios`
- **唯一例外**: CSV 下载可用 `axios.get({ responseType: 'blob' })`(因 `http.get` 不支持 blob)
- SSE 流: `ai.ts` 的 `chatStream` / `runWorkflowStream` 用原生 `fetch` + `ReadableStream.getReader()`,自己解析 `event:` / `data:` 协议

**Stores (Pinia):**
| Store | 职责 |
|-------|------|
| `auth` | token、user、`checkSystemStatus()`(判断是否需 `/setup`)、login/logout |
| `category` | 分类树缓存 + `invalidate()` 在 CRUD 后调用 |
| `chat` | sessions/messages/streaming/SmoothStreamWriter/workflow |
| `ledger` | 当前账本、成员、切换、邀请 |
| `sync` | 移动端离线 → 在线同步队列 |
| `theme` | 暗/亮主题切换 |

**视图与组件:**
- 路由懒加载 `() => import('@/views/...')` 保证首屏 bundle 不爆
- 移动端 `views-mobile/` 独立页面集,共享 `Layout.vue` 风格但布局简化为单列
- 图表统一 ECharts(`AssetTrendLine.vue` 等)
- **标签管理**: 桌面 `views/Categories.vue` 顶层「分类 / 标签」分段切换提供分页标签表格、颜色预览与 CRUD 对话框(`el-color-picker`);移动端 `views-mobile/CategoryManageMobile.vue` + `components/mobile/TagSheet.vue` 对等;记账表单复用 `components/TagPicker.vue` 做输入联想,标签经 `SyncEngine` 同步至离线 sql.js(`tags` + `expense_tags`,并对离线新建标签做 ID 重映射)

**移动端网络与离线通信 (Mobile Networking & Offline):**
- **服务端地址动态配置**: 支持用户在登录页 (`LoginMobile.vue`) 与设置页 (`SettingsMobile.vue`) 自由配置自建后端服务地址（局域网 IP 如 `http://192.168.1.100:8080` 或域名反向代理）；由 `src/utils/server-url.ts` 规范化协议并在 `localStorage` (`minefolio_server_url`) 持久化，自动回退至 `VITE_API_URL` 或内置相对路径
- **一键连通性探测**: 内置 `testServerConnection()` 针对 `/api/system/status` 执行心跳自检，并测量实时网络往返延迟（ms）与验证服务端版本
- **动态网络绑定与密钥重置**: 全局 Axios 实例自动监听地址更新并即时热切换默认 `baseURL` 与请求拦截器；同时通知 `crypto.ts` 自动清空并重新获取目标服务端的 RSA-OAEP 公钥
- sql.js WASM 嵌入为 base64 字符串(`src/db/generated/sql-wasm-base64.ts`),Capacitor WebView 不可依赖网络 fetch
- 本地 SQLite schema 镜像服务端 12 张本地与同步表（含 `ledger_id` 隔离、`account_permissions`、`sync_queue` 与 `sync_meta`），支持 WebCrypto 非导出密钥加密（`idb-key.ts`）
- `stores/sync.ts` 维护待同步队列,联网后按 `ledger_id` 作用域批量同步
- AI SSE 流式接口（`frontend/src/api/ai.ts`）统一使用 `fetch(..., { credentials: 'same-origin' })` 兼容移动端跨域 WebView CORS 预检


**关键不变量:**
- 所有 `onMounted` 异步初始化 MUST 包 `try/catch`
- 并行 API 用 `Promise.allSettled` 而非 `Promise.all`,部分失败不导致整页崩
- 响应信封解构: `http.ts` 统一 unwrap `{code, message, data}` → 抛错或返回 `data`
- `Layout.vue` 的 `.main` 是唯一滚动容器(`height: calc(100vh - 72px); overflow-y: auto`)
- 页面 `.page-header` 用 `justify-content: space-between` + `.header-actions { gap: 8px }`

---

## 6. 安全模型 (Security Boundaries)

### 6.1 总

Minefolio 是**自托管单租户**应用,采用五层防御:网络层 (Nginx)、传输层 (HTTPS,生产必启)、鉴权层 (JWT HS256 + RSA-OAEP 密码加密)、CSRF 层 (Cookie + Header 双轨)、应用层 (输入校验 + 参数化 SQL + 限流)。AI 工具调度额外增加**五级风控** (Permission → Risk → Confirmation → Audit → Trace)。

### 6.2 图

```mermaid
%%{init: {
  'theme': 'base',
  'themeVariables': {
    'background': '#2E3440','primaryColor': '#81A1C1','primaryBorderColor': '#4C566A',
    'primaryTextColor': '#ECEFF4','secondaryColor': '#3B4252','secondaryBorderColor': '#434C5E',
    'secondaryTextColor': '#D8DEE9','lineColor': '#81A1C1','textColor': '#ECEFF4',
    'mainBkg': '#3B4252','nodeBorder': '#4C566A','clusterBkg': '#2E3440',
    'clusterBorder': '#4C566A','titleColor': '#ECEFF4','edgeLabelBackground': '#3B4252',
    'nodeTextColor': '#ECEFF4'
  },
  'flowchart': {'htmlLabels': true, 'curve': 'basis'}
}}%%
graph TB
    subgraph L1["fa:fa-globe L1: 网络层"]
        https["fa:fa-lock HTTPS (生产必启)"]
    end
    subgraph L2["fa:fa-shield-alt L2: 边缘层"]
        nginx["fa:fa-traffic-light Nginx<br/>隐藏 :8080, 静态缓存"]
    end
    subgraph L3["fa:fa-key L3: 鉴权层"]
        jwt["fa:fa-id-card JWT HS256<br/>(MINEFOLIO_JWT_SECRET 必填)"]
        rsa["fa:fa-key RSA-2048 OAEP<br/>密码字段加密落盘"]
    end
    subgraph L4["fa:fa-shield-alt L4: CSRF"]
        cookie["fa:fa-cookie-bite Cookie csrf_token"]
        header["fa:fa-code X-CSRF-Token Header"]
    end
    subgraph L5["fa:fa-cogs L5: 应用层"]
        ratelimit["fa:fa-traffic-light Rate Limit<br/>(auth 写操作)"]
        parameterized["fa:fa-database 参数化 SQL (? 占位符)"]
        inputval["fa:fa-check-square 输入校验"]
        balancelog["fa:fa-clipboard-list 余额审计日志"]
    end
    subgraph L6["fa:fa-robot L6: AI 风控层"]
        permission["fa:fa-key Permission Check<br/>(role vs tool)"]
        risk["fa:fa-exclamation-triangle Risk Check<br/>(五级风险评定)"]
        confirmation["fa:fa-hand-paper Confirmation<br/>(Nonce HMAC 两步确认)"]
        audit["fa:fa-file-audit Audit<br/>(前后状态快照)"]
        trace["fa:fa-project-diagram Trace<br/>(Span + 数据库持久化)"]
    end

    https --> nginx --> jwt --> ratelimit --> ctrl["fa:fa-plug Interface Controller"]
    ctrl --> rsa
    ctrl --> cookie
    cookie -.->|"double submit"| header
    ctrl --> parameterized
    ctrl --> inputval
    parameterized --> repo["fa:fa-hdd Infrastructure Repo"]
    repo --> db["fa:fa-database SQLite/PG"]
    repo --> balancelog
    ctrl --> app["fa:fa-cogs Application Usecase"]
    app --> domain["fa:fa-shield-alt Domain Rules"]
    domain --> parameterized
    app --> L6
    L6 --> trace
    trace --> db
```

### 6.3 分

| 层级 | 控制点 | 实现位置 |
|------|--------|----------|
| **网络** | 生产 MUST 启 HTTPS (Nginx 或前置 LB) | `nginx/nginx.conf` |
| **边缘** | 静态文件由 Nginx 直出,API 反代到 `:8080`,隐藏后端口 | `nginx/nginx.conf` |
| **JWT 鉴权** | HS256, secret 由 `MINEFOLIO_JWT_SECRET` 注入,**启动时若未设置则 FATAL exit** | `common/jwt.c`, `main.c:40-43` |
| **密码加密** | RSA-2048 OAEP 公钥加密落盘,登录时私钥解密校验 | `config/key_manager.c` |
| **CSRF** | 登录时 set `csrf_token` Cookie (HttpOnly=false 让 JS 读),前端 `getCookie('csrf_token')` 注入 `X-CSRF-Token` 头;后端 `csrf_middleware` 校验一致性 | `middlewares/csrf_middleware.c` |
| **CORS** | 白名单 Origin (开发 `*`, 生产域名限定) | `middlewares/cors_middleware.c` |
| **限流** | 仅 auth 写入 (login/register/setup) 走令牌桶 | `middlewares/rate_limit.c` |
| **Security Headers** | X-Content-Type-Options, X-Frame-Options, CSP, Referrer-Policy | `middlewares/security_headers_middleware.c` |
| **参数化 SQL** | **MUST** 使用 `csilk_db_query_param_json(pool, sql, params_json)`,**禁止**任何字符串拼接 | `infrastructure/repositories/*_repo_impl.c` |
| **输入校验** | 数字字段 MUST `db_get_num()`(绕过 JSON 字符串节点);密码长度 ≥ 6;`tx_type_lookup()` 校验;Domain Rules 层额外校验 | `common/db.h:24-46`、`domain/*/rules.h` |
| **审计** | 每次余额变更写 `asset_balance_logs`,asset_id 无外键(删资产后日志保留) | `common/balance.c` → `balance_apply_delta_m()` |
| **Token Versioning** | `users.token_version` 字段: 改密码/重置时 +1, 旧 JWT 立即失效 | `common/jwt.c` |
| **AI 五级风控** | Permission → Risk → Confirmation → Audit → Trace | `services/ai/policy/` + `tools/dispatcher.c` |
| **AI Nonce 防重放** | 二次确认草案含 `nonce` (HMAC-SHA256 签名),单次有效 | `services/ai/policy/confirmation.c` |

**全局错误码表:**

| Code | 含义 | 客户端行为 |
|:----:|------|-----------|
| 0 | OK | 正常处理 |
| 1001 | Unauthorized (JWT 缺失/过期/token_version 不匹配) | 清 token 跳 `/login` |
| 1002 | Bad Request / 校验失败 | 立刻报错,修复后重试 |
| 1003 | Not Found | 立刻报错 |
| 1004 | Conflict / Forbidden | 立刻报错,不重试 |
| 429 | Rate Limited | 指数退避(1→2→4→8s) |
| 5xx | 后端异常 | 静默重试 1 次后报错 |

---

## 7. 部署与构建

### 7.1 总

仓库提供三种部署路径:**本地开发** (`./scripts/dev.sh` 同时起后端 :8080 + Vite :5173)、**容器化生产** (`docker-compose.yml`: 后端镜像 + nginx:alpine 反代)、**手动 Release 构建** (`./scripts/build.sh`: cmake Release + vue-tsc + vite build)。CMake **MUST** 使用 Unix Makefiles(`-G "Unix Makefiles"`),Ninja 存在 stale-dependency bug 禁用。

### 7.2 图

```mermaid
%%{init: {
  'theme': 'base',
  'themeVariables': {
    'background': '#2E3440','primaryColor': '#81A1C1','primaryBorderColor': '#4C566A',
    'primaryTextColor': '#ECEFF4','secondaryColor': '#3B4252','secondaryBorderColor': '#434C5E',
    'secondaryTextColor': '#D8DEE9','lineColor': '#81A1C1','textColor': '#ECEFF4',
    'mainBkg': '#3B4252','nodeBorder': '#4C566A','clusterBkg': '#2E3440',
    'clusterBorder': '#4C566A','titleColor': '#ECEFF4','edgeLabelBackground': '#3B4252',
    'nodeTextColor': '#ECEFF4'
  },
  'flowchart': {'htmlLabels': true, 'curve': 'basis'}
}}%%
graph TB
    subgraph dev["fa:fa-laptop-code 开发"]
        devsh["scripts/dev.sh"] --> cmake["cmake -B build -G Makefiles"]
        cmake --> make["cmake --build build --parallel"]
        make --> backend["build/minefolio :8080"]
        devsh --> vite["npm run dev :5173<br/>(proxy /api → :8080)"]
    end

    subgraph release["fa:fa-box-open Release 构建"]
        buildsh["scripts/build.sh"] --> cbuild["cmake Release"]
        cbuild --> cbin["build/minefolio"]
        buildsh --> fc["npm --prefix frontend run build<br/>(vue-tsc -b + vite build)"]
        fc --> dist["frontend/dist/"]
    end

    subgraph docker["fa:fa-docker Docker 双容器生产部署"]
        df["Dockerfile (后端多阶段)"] --> s1["Stage 1: backend-build (Ubuntu 24.04)"]
        s1 --> s4["Stage 4: runtime (Ubuntu 24.04)"]
        s4 --> bimg["fa:fa-cube minefolio:latest (:8080)"]
        dff["Dockerfile.frontend (前端与网关)"] --> fs1["Stage 1: frontend-build (Node 20)"]
        fs1 --> fs2["Stage 2: nginx:alpine runtime"]
        fs2 --> fimg["fa:fa-cube minefolio-frontend:latest (:80)"]
        dc["docker-compose.yml"] --> bimg
        dc --> tz
        dc --> fimg
        fimg -->|"ports 80:80"| prod["fa:fa-cloud 生产访问 :80"]
        tz["fa:fa-clock 时区
        Asia/Shanghai"] --> bimg
        fimg -.->|"proxy_pass :8080 (动态 DNS)"| bimg
    end

    subgraph mobile["fa:fa-mobile-alt Android 移动端"]
        mb["npm run build:mobile"] --> cap["npx cap sync android"]
        cap --> gradle["./gradlew clean assembleDebug"]
        gradle --> apk["fa:fa-box app-debug.apk"]
    end
```

### 7.3 分

**环境变量矩阵:**

| 变量 | 必填 | 默认 | 说明 |
|------|------|------|------|
| `MINEFOLIO_JWT_SECRET` | **是 (生产)** | 启动 FATAL | JWT HS256 密钥 |
| `MINEFOLIO_ENABLE_CSRF` | 否 | 关 | 开启时 `csrf_middleware` 注册到 `/api` 路由组 |
| `MINEFOLIO_DB_DRIVER` | 否 | 环境变量 | `sqlite` / `postgres` |
| `MINEFOLIO_DB_DSN` | 否 | 环境变量 | 数据库连接串(SQLite 路径 / PG DSN) |
| `MINEFOLIO_TRACE_RETENTION_ROWS` | 否 | `0`（不清理） | `ai_traces` 保留策略：每个用户最多保留的最新 trace 行数，trace 写入后按行数上限裁剪，防止行宽大的 trace 表无限膨胀 |
| `MINEFOLIO_MCP_CACHE_TTL` | 否 | `1800` | MCP stdio 子进程池空闲回收 TTL（秒）：后台调度心跳每 30s 回收空闲超 TTL 的子进程；`<=0` 禁用回收 |
| `MINEFOLIO_AI_HTTP_TIMEOUT_MS` | 否 | `300000` | 聊天模型单次调用 HTTP 超时（毫秒）；`0` = 不限（仅 OpenAI 兼容驱动消费） |
| `MINEFOLIO_PORT` | 否 | `PORT` → `8080` | 监听端口 |
| `HTTP_PROXY` / `HTTPS_PROXY` | 否 | 无 | 容器构建时通过 apt/npm 代理 |
| `TZ` | 否 | `Asia/Shanghai` | 容器时区；runtime 镜像安装 `tzdata`，并通过 `/etc/localtime` 挂载保证后端 `localtime`/`strftime` 输出一致 |

**后端构建命令:**

```bash
cd backend
cmake -B build -G "Unix Makefiles"   # MUST use Makefiles (Ninja has stale-dep bugs)
cmake --build build --parallel
./build/minefolio                     # DB config via env: MINEFOLIO_DB_DRIVER / MINEFOLIO_DB_DSN
./tests/test_full.sh                  # 全量回归测试
```

**前端构建命令:**

```bash
cd frontend
npm install
npm run dev          # :5173
npm run build        # vue-tsc -b && vite build (MUST 0 errors)
npm test             # vitest (mobile config, jsdom)
npm run build:mobile # vite build --mode mobile → dist-mobile/
npx cap sync android
cd android && ./gradlew clean assembleDebug
```

**完整验证:**

```bash
cmake --build backend/build --parallel && npm --prefix frontend run build
```

**集成测试套件 (`backend/tests/test_*.sh`, 共 30 个脚本, `scripts/test.sh` 纳管 26 个 canonical fast 套件):**

| 脚本 | 覆盖范围 | 说明 |
|------|---------|------|
| `db_helper.sh` | 跨引擎测试脚手架 (端口冲突自愈、子进程托管、双引擎重置) | 桩模块 |
| `test_db_helper.sh` | 测试辅助桩自测 | `db_helper` 自测 |
| `test_link.sh` | auth + 账户维度 + CRUD + 余额联动 + PnL + CSV + 分页 + 备份 + Skills + AI 工作流 | ~257 assertions (双引擎) |
| `test_full.sh` | 早期全量功能综合测试 (auth / CRUD / transfer / DCA / CSV) | SQLite |
| `test_ledgers.sh` | 多账本空间 + 成员与账户/字段 RBAC | 双引擎 |
| `test_2fa.sh` | TOTP 2FA 密钥生成、二维码、启用/禁用、登录验证 | 双引擎 |
| `test_dca_cashflow.sh` | DCA 定投周期执行、现金流日历推演 | 双引擎 |
| `test_ai_trace.sh` | AI 对话追踪、Token 消耗、工具调用 Span | 双引擎 |
| `test_ai_tool_call.sh` | AI 工具调用循环回归 (mock OpenAI 流式工具) | 双引擎 |
| `test_ai_truncate.sh` | AI 编辑重发历史截断测试 | SQLite |
| `test_ai_loop_hardening.sh` | 重试、预算收敛、去重拦截、超时、确认令牌强制拦截 | SQLite |
| `test_ai_news_isolation.sh` | Market Pulse 财经早报用户/账本隔离与隐私脱敏 | SQLite |
| `test_market_sync.sh` | 多源行情拉取、缓存、批量同步 | 双引擎 |
| `test_fx_oauth.sh` | 汇率、FX 汇兑损益、OCR 票据识别、OAuth2/OIDC SSO | 双引擎 |
| `test_mcp.sh` | MCP stdio/HTTP 服务配置、工具缓存刷新与对话分发路由 | SQLite |
| `test_mcp_server.sh` | 外部客户端视角 `/mcp` JSON-RPC (initialize/tools/list/tools/call、鉴权、限流) | SQLite |
| `test_report_isolation.sh` | 月度支出/报表 user_id + ledger_id 隔离回归 | SQLite |
| `test_scheduler.sh` | 调度中心 CRUD、内置任务、启停开关、运行日志与通知通道 | 双引擎 |
| `test_im_bot.sh` / `test_im_bind_auth.sh` / `test_gateway.sh` | IM 机器人绑定、自助 `bind-auth`、防抢占与 Gateway CLI 全链路 | 双引擎 |

另有辅助调试脚本 `test_link_nocleanup.sh`。Gateway 单测：`npm --prefix gateway test`（21 个测试文件 / 88 条用例，覆盖 OneBot / WeChat / iLink / 媒体安全校验）。

**CTest 单元测试 (`backend/tests/unit/`, 131 个 C 单测 + 1 个 CLI 测试共 132 项 CTest 目标):**

核心测试覆盖矩阵：
- **金融核心与账本引擎**: `test_currency`, `test_decimal`, `test_money`, `test_quantity`, `test_price`, `test_rate`, `test_pnl`, `test_fx`, `test_fx_semantics`, `test_ledger_math`, `test_ledger_engine`, `test_ledger_rebuild_checkpoint`, `test_transaction_lots`, `test_cost_basis_fifo`, `test_financial_precision_edge`
- **DDD 领域规则与用例 (19 独立 + 仓储/用例)**: `test_domain_{transaction,asset,portfolio,cashflow,market,auth,ai,mcp,skill,account,tag,category,ledger,dca,cost_basis,pnl,performance,position,multi_currency}`, `test_domain_repositories`, `test_database_repository`, `test_migration_engine`, `test_account_usecases`, `test_account_rbac`, `test_tag_usecases`, `test_category_usecases`, `test_report_services`, `test_portfolio_pnl_alignment`
- **统一 AI Runtime、MCP 与风控**: `test_ai_runtime`, `test_ai_tools`, `test_ai_policy`, `test_mcp_pool`, `test_policy_mcp_risk`, `test_ai_summary`, `test_ai_mask`, `test_ai_token_compact`, `test_ai_action_confirm`, `test_ai_batch_confirmation`, `test_nonce_persistence`, `test_ai_prompt_injection_defense`, `test_ai_config_provider`, `test_ai_news_privacy`, `test_skill_repository`, `test_mcp_client_io`, `test_mcp_stderr_capture`, `test_mcp_child_sanitation`, `test_mcp_unauth_protocol`, `test_ai_parallel_tools`, `test_workflow_step_error`, `test_workflow_branching`, `test_summary_worker_pool`
- **调度、灾备与安全**: `test_cron_parser`, `test_scheduler_migration`, `test_scheduler_repo`, `test_scheduler_engine`, `test_scheduler_idle_sleep`, `test_wechat_push_service`, `test_wal_checkpoint`, `test_db_backup`, `test_async_task_manager`, `test_tx_scope_nesting`, `test_file_parser_mkstemps`, `test_auth_2fa_lifecycle`, `test_oauth_security`, `test_secret_provider`

运行（按 `AGENTS.md` 规范使用内存隔离脚本或 `backend/build`）:
```bash
./backend/tests/run_isolated.sh -m 4G -j 4 unit build
```

**Dockerfile 关键技术:**
- 三阶段构建: backend-build (Ubuntu 24.04 + gcc-14) → frontend-build (Node 20) → nginx:alpine runtime
- `deps/` 目录缓存 csilk FetchContent,离线可重现构建
- `hosts` 文件 bind mount 绕开 Docker 内嵌 DNS 故障
- runtime 镜像安装 `tzdata`，容器默认时区 `Asia/Shanghai`，保证后端 `localtime`/`strftime` 输出一致

---

## 8. 选型对比 (Technology Choices)

### 8.1 架构风格: DDD 四层 vs 传统三层

| 维度 | 传统三层 (Controller→Service→Repository) | **DDD 四层 (Domain→App→Infra→Interface)** ✅ |
|:-----|:---------------------------------------:|:--------------------------------------------:|
| 业务规则内聚度 | 分散在 Service 层 | **集中在 Domain 层**,纯 C,无外部依赖 |
| 可测试性 | 需 Mock DB + HTTP | **Domain 规则零 Mock 纯单测** |
| 持久化关注点 | 混入 Service | **Infrastructure 层隔离**,Domain 不知道 DB |
| 迁移成本 | 低 (当前) | 中 (需逐步迁移,双注册过渡期) |
| 长期维护 | 业务规则随 Service 膨胀 | **规则明确,接口契约清晰** |

**结论**: 选 DDD 四层是 Minefolio v1.2+ 的核心架构决策。当前全部 **25 个 Domain / 26 个 Application 业务域** 已完成迁移，Legacy 双轨代码已完全清除。

### 8.2 后端语言: C23 vs Go vs Rust

| 维度 | C23 (csilk) ✅ | Go (net/http + Gin) | Rust (Axum + sqlx) |
|:-----|:--------------:|:-------------------:|:------------------:|
| **系统复杂度** | ⭐⭐⭐⭐⭐ 5/5 (手动内存/字符串) | ⭐⭐ 2/5 | ⭐⭐⭐ 3/5 |
| **运维成本** | ⭐⭐⭐⭐ 4/5 (无 GC,可预测延迟) | ⭐⭐⭐ 3/5 (GC 偶发 STW) | ⭐⭐⭐ 3/5 |
| **吞吐量 (单节点)** | 50k+ QPS,P99 ≤ 5ms | 20-30k QPS,P99 ≤ 20ms | 40k+ QPS,P99 ≤ 10ms |
| **数据一致性** | 完全控制,无 GC 暂停 | GC 暂停可见,弱实时 | 完全控制 |
| **冷启动** | < 10ms | ~50ms | ~30ms |
| **迭代速度** | 编译慢,header 依赖严格 | 快 | 中等 |
| **生态** | 自研 csilk(轻) | 庞大 | 中等 |

**结论**: 选 C23 + csilk 是为了**单节点极限吞吐 + 可预测延迟 + 完全控制资源**;DDD 分层弥补了 C 开发速度问题,通过明确的接口契约降低耦合。

### 8.3 数据库: SQLite vs PostgreSQL

| 维度 | SQLite ✅ 默认 | PostgreSQL |
|:-----|:-------------:|:----------:|
| **单机部署复杂度** | ⭐ 1/5 (单文件) | ⭐⭐⭐ 3/5 (服务+权限) |
| **并发写** | 单写者,文件锁 | MVCC 高并发 |
| **运维成本** | 0 (无服务) | 中 (备份/调参) |
| **SQL 完整度** | 95% 常用 | 100% |
| **适合场景** | 单用户/家庭自托管 | 多租户/集群 |

Minefolio 采用下沉至 csilk 框架的原生**正式版本化迁移系统 (Database Migration System)**（`<csilk/drivers/db/migration.h>`），彻底替换历史上的动态字段检测与硬编码 ALTER TABLE：
- **规范化版本脚本**：按 Flyway 规范统一组织于 `backend/sql/migrations/{sqlite,postgres}/`，文件命名格式 `V<num>__<name>.sql`（`V001`~`V066` 共 65 组脚本，跳过 `V063`，其中 `V060`–`V066` 覆盖行情源配置、导入规则 v2、交易标签、预算增强、刷新令牌与账本/资产复合索引）。
- **版本记录与审计 (`schema_migrations`)**：记录每个已应用的迁移版本、名称、SHA-256 校验和、应用时间及执行毫秒耗时。
- **分布式并发互斥锁 (`schema_migration_lock`)**：通过数据库行锁与租约超时防死锁机制，有效防止多实例并行迁移竞争。
- **PostgreSQL 原生 Prepared Statement 支持**：csilk PostgreSQL 驱动原生实现 `?` 转 `$1, $2, ...` 重写、`PQprepare`/`PQexecPrepared` 编译与执行、类型绑定与 `DEALLOCATE` 释放，确保并发锁及迁移语句在 SQLite / PostgreSQL 下均稳定执行。
- **双引擎集成测试与 CI 双轨验证 (`backend/tests/db_helper.sh`)**：13 个双引擎测试脚本统一通过 `db_helper.sh` 封装端口冲突自愈、多进程生命周期管控与跨引擎 schema 重置；CI 流水线 (`.github/workflows/ci.yml`) 设有独立的 `backend` (SQLite)、`backend-postgres` (PostgreSQL 16 容器环境下运行 CTest + 12 个集成套件)、`frontend` 与 `gateway` Jobs。
- **跨平台哈希规范化**：计算校验和时自动规范化 CRLF/LF 换行符并修剪尾随空白，杜绝跨平台或跨编辑器修改导致的校验和漂移。
- **存量生产平滑升级 (Auto-Baseline)**：自动检测已有业务表数据库，并将基准版本自动标记为已应用，**严禁且无需清空生产环境数据库**。

### 8.4 AI Streaming 缓冲: 两层 vs 单层

| 方案 | 单层 (UI RAF 抽稀) | 单层 (setTimeout 50ms) | **两层 (SSE→RAF + 渲染分层)** ✅ |
|:-----|:------------------:|:---------------------:|:-------------------------------:|
| 平滑度 | 高 | 中 (抖动) | 高 |
| 网络突发吸收 | 弱 (UI 卡顿) | 弱 | 强 (RAF drain) |
| 渲染开销 | 高 (每帧 markdown) | 中 | **低** (尾部 plain text) |
| 复杂度 | 低 | 低 | 中 |

---

## 9. 关键指标 (SLI/SLO)

| 指标 | 目标 | 实测参考 |
|------|------|----------|
| **API 端到端 P50 延迟** | ≤ 30ms | 25ms (SQLite 本机) |
| **API 端到端 P99 延迟** | ≤ 150ms | 120ms |
| **AI 首 token 延迟 (TTFT)** | ≤ 1.5s | 800ms-2s (取决于 LLM) |
| **AI 流式吞吐 (前端打字)** | 60-240 cps (自适应) | 60Hz RAF |
| **DB 连接池大小** | 默认 8,可调 | csilk `csilk_db_pool_t` |
| **行情同步周期** | 5min / 30min (按 asset 配置) | 可在 `market_scheduler` 配置 |
| **前端首屏 JS 体积** | ≤ 1.5MB gzipped | 1.25MB 主 + 路由懒加载 |
| **后端二进制体积** | ≤ 5MB strip | 4.2MB |
| **后端冷启动** | ≤ 50ms | 30ms |
| **并发连接** | ≥ 10k (单节点) | epoll-based csilk |
| **集成测试覆盖** | 21 个测试脚本（13 个双引擎 `db_helper.sh` 支持） | `test_*.sh` + CI 双轨 |
| **CUnit/CTest 单测覆盖** | 120 项 (ASan) / 122 项 (Desktop) 全通过 | CTest |
| **前端单测覆盖** | 127 套活跃 Vitest (712 用例) + IM 网关测试 | Vitest / Node test |
| **定点精度** | 128-bit 定点,scale ≤ 18 | 遵守 ADR-006 入口字符串 + `CAST(... AS TEXT)` 全链路零 `double` 绑参 |
| **AI 风控评估延迟** | ≤ 5ms/tool | 纯 CPU 规则,无 IO |

---

## 10. 已知风险与缓解 (Known Issues & Mitigations)

| # | 风险 | 影响 | 缓解措施 |
|:-:|------|------|----------|
| 1 | csilk 上游偶发崩溃（历史 v0.5.2 记录） | 服务中断 | 见 `docs/csilk-v0.5.2-crash-report.md`;当前 `GIT_TAG` 固定为 `v2.0.3`（`CSILK_ENABLE_OPENAPI=OFF` 绕过 CMake 3.31 链接冲突），遇回归可追踪升级 |
| 2 | 移动端 sql.js WASM 体积大 (~1MB base64) | APK 增大 | 已接受;考虑用 `vite-plugin-compress` |
| 3 | 单写者 SQLite 写入瓶颈 | 高并发写阻塞 | PG 可选;热点表可考虑分片 |
| 4 | AI 流式 SSE 长连接占用 fd 与事件循环 | 高并发流式推送阻塞 | `common/sse_async` 将推理与工具循环卸载到独立线程池，`csilk_ctx_acquire_async` + `csilk_dispatch` 回写事件循环；前端配 `AbortController` |
| 5 | LLM 成本失控 | 余额击穿 | ai_traces 表记录每条 cost;`ai_settings` 可设 rate limit |
| 6 | 离线移动端冲突 | 数据不一致 | V058 `updated_at` 增量 `?updated_since` + `/api/sync/tombstones` 删除同步 + `If-Match` 乐观锁（1004 携带 `remote_payload` 供手动重试/丢弃） |
| 7 | Ninja stale-dep | 编译错误 | **MUST** 用 Unix Makefiles |
| 8 | JWT secret 泄露 | 全账户失陷 | 强制 env 注入;定期轮换 `token_version` 失效所有旧 token |
| 9 | Ledger Engine 重建性能 | 大用户资产重算耗时 | 异步后台 rebuild + progress polling |
| 10 | 128-bit 定点溢出 | 计算结果错误 | 所有操作返回 `decimal_err_t`;上层 MUST 检查返回值 |
| 11 | 新旧架构双注册路由冲突（历史） | API 重复响应 | 已于 DDD 收敛重构中彻底移除 legacy 控制器与仓储（现仅 27 组单一注册控制器） |

---

## 11. 附录

### 11.1 路由表 (完整)

| 域 | 端点前缀 | 模块 | 架构层 |
|----|----------|------|--------|
| 鉴权 | `/api/auth/*` | `interfaces/http/controllers/auth_controller.c` → `application/auth/` | |
| 初始化 | `/api/setup`, `/api/system/status` | `interfaces/http/controllers/auth_controller.c` | |
| 分类 | `/api/categories` | `interfaces/http/controllers/category_controller.c` → `application/` | |
| 账户 | `/api/accounts`, `/api/accounts/:id` | `interfaces/http/controllers/account_controller.c` → `application/account/` | |
| 资产 | `/api/assets`, `/api/assets/:id/logs` | `interfaces/http/controllers/asset_controller.c` → `application/asset/` | |
| 交易 | `/api/transactions`, `/api/transactions/batch` | `interfaces/http/controllers/transaction_controller.c` → `application/transaction/` | |
| 日常收支 | `/api/daily-expenses` | `interfaces/http/controllers/daily_expense_controller.c` → `application/` | |
| 标签 | `/api/tags`, `/api/tags/:id`, `/api/tags/suggestions`（与收支的关联通过 `/api/daily-expenses` 的 `tags` 字段写入） | `interfaces/http/controllers/tag_controller.c` → `application/tag/` | |
| 转账 | `/api/transfers` | `interfaces/http/controllers/transfer_controller.c` → `application/` | |
| 报表 | `/api/reports/*` (asset/expense/holdings/cashflow) | `interfaces/http/controllers/report_controller.c` → `application/report/` | |
| 导入导出 & 智能规则 | `/api/import/*`, `/api/export/*`, `/api/import-rules*`, `/api/receipts/scan` | `import_export_controller.c` / `import_rule_controller.c` / `receipt_controller.c` | |
| AI 与工作流 | `/api/ai/chat` (SSE), `/api/ai/sessions/*`, `/api/ai/workflows/*`, `/api/ai/actions/confirm*`, `/api/settings/ai*` | `interfaces/http/controllers/ai_controller.c` → `application/ai/` | |
| Agent Skills & News | `/api/ai/skills*`, `/api/ai/news*` | `skill_controller.c` / `ai_news_controller.c` | |
| MCP 客户端与服务 | `/api/ai/mcp/*`, `POST /mcp` | `ai_mcp_controller.c` / `mcp_server_controller.c` | |
| 文件 | `/api/files/*` | `interfaces/http/controllers/file_controller.c` → `application/file/` | |
| AI 追踪 | `/api/ai/traces*` | `interfaces/http/controllers/ai_trace_controller.c` → `application/ai/` | |
| 行情 | `/api/market/*` (quote, indices, exchange-rates, fx-history, sync) | `interfaces/http/controllers/market_controller.c` → `application/market/` | |
| DCA | `/api/dca/plans*`, `/api/dca/executions*` | `interfaces/http/controllers/dca_controller.c` → `application/dca/` | |
| 周期账单与贷款 | `/api/recurring-bills*` | `interfaces/http/controllers/recurring_bill_controller.c` → `application/recurring/` | |
| 双向现金流 | `/api/cashflow/*` (含 `include_outflows`, `horizon_days`) | `interfaces/http/controllers/cashflow_controller.c` → `application/cashflow/` | |
| 账本与账户 RBAC | `/api/ledgers*`, `/api/ledgers/:ledger_id/accounts/:id/permissions*` | `interfaces/http/controllers/ledger_controller.c` / `account_controller.c` | |
| 调度中心 & IM | `/api/scheduler/*`, `/api/im/*` | `scheduler_controller.c` / `im_bot_controller.c` | |
| 异步任务 & 管理员/备份 | `/api/tasks*`, `/api/system/backup/*` | `task_controller.c` / `admin_controller.c` | |
| 移动端增量同步 | `/api/sync/tombstones` + 6 实体 `?updated_since` / `If-Match` | `interfaces/http/controllers/sync_controller.c` → `application/sync/` | |
| 健康检查 | `/healthz` | `interfaces/http/server_bootstrap.c` (`minefolio_healthz_handler`) | 暴露不透明 `instance_id`、`started_at`、`active_instances`、`multi_replica_detected` 及 `X-Minefolio-Instance-Id` 响应头；依赖 `runtime_instances` 租约表（V069 / `instance_guard`）做启动期与心跳多副本探测 |

### 11.2 关键文件索引

| 路径 | 用途 |
|------|------|
| `backend/src/interfaces/http/server_bootstrap.c` | 服务装配、middleware 栈、34 组路由注册、服务初始化 |
| `backend/src/interfaces/http/controllers/*_controller.c` | 37 个 HTTP 控制器 (全部委托到 application 层) |
| `backend/src/application/*/` | 26 个应用域模块 (含 `usecases.c` 及拆分子模块 + `async_task_manager.c`) |
| `backend/src/domain/*/entity.h` | 25 个领域目录中的纯业务实体定义 |
| `backend/src/domain/*/repository.h` | 对应业务域的仓储契约接口 |
| `backend/src/domain/*/rules.h` | 对应业务域的业务规则函数 (含 `rules.c` 实现) |
| `backend/src/infrastructure/repositories/*_repo_impl.c` | 40 个 `*_repo_impl.c` + `asset_repo_write.c` SQL 仓储实现 (零 legacy repo 残留) |
| `backend/src/core/financial/decimal.h` | 128 位定点十进制引擎 |
| `backend/src/core/financial/money.h` | 绑定 currency 的金额强类型 |
| `backend/src/core/financial/currency.h` | ISO 4217 货币模型 |
| `backend/src/core/ledger/ledger_engine.h` | 事件溯源账本核心接口 |
| `backend/src/core/ledger/ledger_types.h` | ledger_tx_t / position/account state |
| `backend/src/services/ai/model/` | AI 请求/响应/provider/model |
| `backend/src/services/ai/policy/` | AI 五级风控策略 |
| `backend/src/services/ai/runtime/` | AI 会话/循环/上下文/预算运行时 |
| `backend/src/services/ai/tools/` | AI 工具注册/分发/Schema (78 内置工具 [22 internal_only / 56 LLM 可见] + MCP 客户端池) |
| `backend/src/services/ai/trace/` | AI 追踪 Span/导出器 |
| `backend/src/services/ai/workflow/` | AI 工作流 Graph/Executor/Engine |
| `backend/src/services/ai/workflows/` | 13 个注册财务工作流实现 |
| `backend/src/core/scheduler/` | Cron 调度中心引擎与动态休眠工作池 |
| `backend/src/common/balance.h` | 余额符号翻转 + 持仓核算 |
| `backend/tools/reset-password.c` | 独立运维 CLI 工具 (`reset` / `verify` / `list` / `disable-2fa`) |
| `csilk (csilk/drivers/db/migration.h)` | 数据库迁移引擎 (自 csilk `v1.2.0` 起下沉，当前基线 `csilk v2.0.3`，提供 checksum、分布式锁、auto-baseline) |
| `backend/sql/migrations/{sqlite,postgres}/` | 版本化迁移文件 (`V001`~`V067`，66 组脚本，跳过 `V063`) |
| `backend/sql/migration.sql` | SQLite 57 表全量基线（叠加 `V060`–`V066` 增量共 63 张业务表） |
| `backend/sql/migration_postgres.sql` | PostgreSQL 57 表全量基线（叠加 `V060`–`V066` 增量共 63 张业务表） |
| `backend/tests/test_link.sh` | 核心闭环集成测试 (~257 assertions) |
| `backend/tests/test_*.sh` | 30 个集成与辅助脚本（支持 SQLite / PostgreSQL 双引擎验证） |
| `backend/tests/unit/test_*.c` | 131 个 C 单元测试源文件 |
| `desktop/` / `desktop-win/` | Linux (GTK3+WebKitGTK 双模式) 与 Windows (Win32+WebView2 瘦客户端) 原生桌面端 |
| `gateway/` | IM 机器人网关 (Node >= 18，OneBot / iLink / 媒体 OCR 预校验 + 21 个测试文件) |
| `frontend/src/utils/http.ts` | axios + JWT + CSRF |
| `frontend/src/stores/chat.ts` | SmoothStreamWriter |
| `frontend/src/components/ChatMessageContent.vue` | 流式渲染分层 |
| `frontend/src/router/index.ts` / `mobile.ts` | 桌面 (25 视图) / 移动 (13 视图) 独立路由 |
| `frontend/src/db/schema.ts` | 移动端离线 schema (12 张表，支持 WebCrypto IDB 加密) |
| `Dockerfile` | 多阶段构建（含 `minefolio` 与 `reset-password`） |
| `docker-compose.yml` | 生产编排（支持 `postgres` 与 `im` profiles） |
| `docs/csilk-v0.5.2-crash-report.md` | 历史崩溃分析归档 |

### 11.3 版本与维护

- **后端标准**: C23 (gcc-14),CMake 3.16+,必须 Unix Makefiles
- **前端标准**: Node.js 20+ (CI 使用 Node 22),npm,vue-tsc strict mode 必传
- **数据库**: SQLite ≥ 3.35 (WAL, 支持 RETURNING 语法) 或 PostgreSQL ≥ 14 (推荐 16)
- **构建产物**: 后端 4-5MB 二进制,前端主包 + 按路由懒加载分块
- **CI 验证命令**:
  ```bash
  ./backend/tests/run_isolated.sh -m 4G -j 4 unit backend/build-asan  # 131 个 CTest 单测（内存隔离）
  npm --prefix frontend run build
  npm --prefix frontend test                                          # 143 个前端 Vitest 套件
  npm --prefix gateway test                                           # 21 个 IM 网关测试文件 / 88 条用例
  ./backend/tests/test_link.sh                                        # 核心集成回归 (SQLite)
  # PostgreSQL 集成测试验证 (CI 自动执行)：
  MINEFOLIO_DB_DRIVER=postgres MINEFOLIO_DB_DSN="host=localhost port=5432 user=postgres password=postgres_password dbname=minefolio_test sslmode=disable" ./backend/tests/test_link.sh
  ```

---

> **文档维护**: 任何架构级变更 (新模块、跨层依赖反转、DB schema 演化) MUST 更新本文档并随 PR 提交。

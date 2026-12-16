# Minefolio IM 网关与对话记账演进设计方案

> **版本基线**: `v1.6.3`（`master` HEAD） · **目标版本**: `v1.7.x` · **下一迁移号**: `V067`
>
> **状态**: 已实现（M1–M4，v1.7.x） · **日期**: `2026-12-16`
>
> **覆盖范围**: C23 后端（`/api/im/*`、`/api/gateway/im/*`、OCR 管道、SQLite/PostgreSQL 双方言迁移）、Node IM 网关（`gateway/`，聚焦 QQ OneBot v11 与微信 iLink）、Vue 3 桌面端与移动端。

---

## 1. 背景、现状审计与演进目标

### 1.1 现状对比与真实缺口

当前仓库中实际存在两条并行但割裂的 IM 链路：

| 维度 | 链路 A：通用绑定网关（QQ / 普通微信） | 链路 B：微信 iLink 独立实例（V035 + V039） |
| :--- | :--- | :--- |
| **数据表与能力开关** | `im_bot_bindings`（`V027` 已有 `scope` 列），但 `im_bot_controller.c` 写死 `"readonly"`，无切换接口 | `im_bot_instances`（`V035`）+ `V039` `capability`（`readonly` / `query+confirm`）+ `im_pending_actions` |
| **鉴权与凭证模型** | 每用户签发 365 天 JWT 存 `gateway/im_bindings.json`；未接 `X-Gateway-Token`，存在过期/吊销与刷新痛点 | 网关统一持 `MINEFOLIO_GATEWAY_TOKEN`（`X-Gateway-Token`，`gateway_auth_check`），后端查库映射 `mf_user_id` |
| **可用写入提案** | 零写入工具，强迫写操作退回 App | 仅捕获 `propose_daily_expense`，不支持 `propose_transfer` / `propose_transaction` |
| **多模态 / 小票** | `gateway/adapters/onebot.js` 仅读 `raw_message` 文本，跳过图片 | `gateway/ilink/monitor.js` 仅认 `type===1/3` 文字与语音转文字，图片直接回复"仅支持文字消息" |
| **确认与编辑渠道** | 无 | 仅微信回复 `确认 <8位短码>`，不支持取消指令、无 App 待确认列表与深链微调确认 |
| **金额精度边界** | N/A | `im_bot_usecases.c` / `im_bot_instance_usecases.c` 仍存在 `double` 与 `%.2f` 回退格式化 |

### 1.2 演进目标（已对齐范围）

1. **全量写入提案闭环**：将 `V039` 泛化为平台无关的统一提案确认引擎，允许在显式开启 `query+confirm` 后覆盖 **日常收支（`daily_expense`）+ 账户转账（`transfer`）+ 证券/基金交易（`transaction`）**，单轮最多捕获 5 条提案并严格遵循 ADR-006 字符串精度契约。
2. **图片小票 OCR 直出草案**：复用 `receipt_usecases.c` 的多模态识别、PII 脱敏、分类与 `import_rules` 匹配能力，QQ 与微信 iLink 发送小票/支付截图后直接生成 `im_pending_actions` 草案并回传短码。
3. **双通道互斥确认（IM 短码 + App 深链微调）**：IM 内支持 `确认 <短码>` / `取消 <短码>` / `待确认`；同时开放 App/Web 待确认队列与 `minefolio://im-pending?code=<8-CHAR>` 深链，支持修正分类、账户或金额后一键落账，与 IM 端共享原子消费锁。
4. **网关鉴权收口**：收口 [im-bot-integration-guide.md](im-bot-integration-guide.md#L141-L146) 遗留的凭证刷新问题，为 `im_bot_bindings` 新增 `/api/gateway/im/bindings/*` 托管路由（统一 `X-Gateway-Token` 鉴权），并保持原有 `/api/im/:platform/*` 向后兼容。
5. **平台聚焦与可拓展性**：本期落地 **QQ（OneBot v11）** 与 **微信（iLink）** 全能力对齐，同时将平台校验与适配器接口抽离为注册表，为后续接入 Telegram / 飞书等低风控官方 Bot 平台保留零破坏扩展点。

---

## 2. 系统架构与核心数据流

### 2.1 统一网关与后端分层架构

```mermaid
flowchart TB
    subgraph im["IM 客户端与适配器 (gateway/)"]
        qq["QQ (OneBot v11 / NapCat)<br/>adapters/onebot.js (文本 + 图片CQ/段)"]
        wx["微信个人号 (iLink)<br/>ilink/monitor.js (文本 + 语音 + 图片)"]
        core_gw["gateway/index.js<br/>统一命令解析 + 媒体预处理 + X-Gateway-Token"]
        qq --> core_gw
        wx --> core_gw
    end

    subgraph api["Interfaces HTTP 入口 (backend/src/interfaces/http/controllers/)"]
        gw_bind["/api/gateway/im/bindings/*<br/>X-Gateway-Token 鉴权"]
        gw_inst["/api/gateway/im/instances/*<br/>X-Gateway-Token 鉴权"]
        app_im["/api/im/bindings/* & /api/im/pending-actions/*<br/>JWT + CSRF (App/Web)"]
    end

    subgraph app["Application & Services"]
        im_uc["im_bot_usecases / im_bot_confirm_usecases<br/>/ im_bot_ocr_usecases"]
        ocr["receipt_scan_extract_structured()<br/>视觉 OCR + 分类/规则匹配"]
        runtime["AI Runtime (loop.c)<br/>仅暴露 readonly + propose_*"]
        confirm_uc["统一 Confirm/Cancel 引擎<br/>ADR-006 + RBAC + Savepoint"]
    end

    subgraph data["持久化与账本核心"]
        db[("im_bot_bindings / im_bot_instances<br/>im_pending_actions (V067) / ai_consumed_nonces")]
        ledger["confirm_proposed_* -> Ledger Engine<br/>(事务落账 + 余额更新)"]
    end

    core_gw --> gw_bind
    core_gw --> gw_inst
    gw_bind --> im_uc
    gw_inst --> im_uc
    app_im --> confirm_uc
    im_uc -->|"纯文本/语音"| runtime
    im_uc -->|"图片 Data URI"| ocr
    ocr -->|"propose_daily_expense"| db
    runtime -->|"propose_* 捕获"| db
    im_uc -->|"确认/取消短码"| confirm_uc
    confirm_uc --> db
    confirm_uc --> ledger
```

### 2.2 对话提案 / 小票 OCR 与双通道确认时序

```mermaid
sequenceDiagram
    autonumber
    actor User as 用户 (QQ / 微信)
    participant GW as Gateway (onebot / ilink)
    participant API as Minefolio Backend
    participant OCR as 视觉 OCR / AI Runtime
    participant DB as im_pending_actions & Ledger
    participant App as Web / Mobile App

    alt 路径 A：自然语言记账 (收支 / 转账 / 股票交易)
        User->>GW: "买 100 股 AAPL 成交价 225.5 用美股账户"
        GW->>API: POST /api/gateway/im/.../chat (X-Gateway-Token)
        API->>OCR: AI Runtime (readonly + propose_*)
        OCR->>DB: 调用 propose_transaction -> HMAC draft_token
        API->>DB: 写入 im_pending_actions (code="K9M4P2TX", status="pending")
        API-->>GW: 摘要 + "确认 K9M4P2TX / 取消 K9M4P2TX" (+ 可选 App 链接)
    else 路径 B：发送小票 / 支付截图
        User->>GW: [图片] (+ 可选附言 "用招行卡")
        GW->>GW: 下载/解密媒体 -> 校验<=4MB/魔数 -> Base64 Data URI
        GW->>API: POST /api/gateway/im/.../chat { image_data_uri, message }
        API->>OCR: receipt_scan_extract_structured()
        OCR-->>API: amount/date/category_id/counterparty
        API->>DB: 调度 propose_daily_expense -> 写入 im_pending_actions
        API-->>GW: 识别摘要 + 短码 + App 编辑链接
    end

    alt 分支 1：IM 直接确认
        User->>GW: "确认 K9M4P2TX"
        GW->>API: POST /api/gateway/im/.../confirm { im_user_id, code }
        API->>DB: 校验能力档/账本权限 -> 执行 confirm_proposed_* -> 原子置 confirmed
        API-->>GW: "已记账：买入 AAPL 100 股..."
    else 分支 2：App 微调后确认
        User->>App: 打开 minefolio://im-pending?code=K9M4P2TX
        App->>API: POST /api/im/pending-actions/K9M4P2TX/confirm { overrides }
        API->>DB: 校验 JWT+CSRF+RBAC -> 重签参数 -> 执行 confirm_proposed_* -> 原子置 confirmed
        API-->>App: 返回落账记录并触发 minefolio:data-updated
    end
```

---

## 3. 数据模型与双引擎迁移设计（`V067`）

### 3.1 `im_bot_bindings` 现有列复用

`V027__im_bot_bindings.sql` 已定义 `scope TEXT NOT NULL DEFAULT 'readonly'` 与 `enabled INTEGER NOT NULL DEFAULT 1`，且仓储接口 [im_bot_repo_impl.c](../../backend/src/infrastructure/repositories/im_bot_repo_impl.c) 已提供 `mf_im_bot_repo_lookup()` 读出 `scope`。因此 **`im_bot_bindings` 无需表结构变更**，仅需补齐以下仓储函数：
- `mf_im_bot_repo_set_scope(pool, user_id, platform, im_user_id, scope)`：校验 `scope` 为 `'readonly'` 或 `'query+confirm'` 后更新绑定，非本人绑定返回 `-3`。
- `mf_im_bot_repo_lookup_with_enabled(...)`：同时返回 `mf_user_id`、`scope` 与 `enabled`，确保被禁用绑定在网关链路下立即失效。

### 3.2 `V067__im_pending_actions_v2.sql`（SQLite / PostgreSQL 双方言）

扩展 `V039` 引入的 `im_pending_actions`，使其支持多平台查询、账本锁定、来源区分与取消/过期状态追踪：

| 新增字段 | SQLite 类型 | PostgreSQL 类型 | 约束 / 默认值 | 说明 |
| :--- | :--- | :--- | :--- | :--- |
| `platform` | `TEXT` | `TEXT` | `NOT NULL DEFAULT 'wechat'` | `'qq'` / `'wechat'`（预留扩展） |
| `im_user_id` | `TEXT` | `TEXT` | `NOT NULL DEFAULT ''` | 渠道侧用户 ID（如 `123456` / `ilink:...`） |
| `ledger_id` | `INTEGER` | `BIGINT` | `NOT NULL DEFAULT 0` | 提案生成时锁定的目标账本 ID |
| `source` | `TEXT` | `TEXT` | `NOT NULL DEFAULT 'chat'` | `'chat'` \| `'receipt_ocr'` |
| `status` | `TEXT` | `TEXT` | `NOT NULL DEFAULT 'pending'` | `'pending'` \| `'confirmed'` \| `'cancelled'` \| `'expired'` |
| `summary_json` | `TEXT` | `TEXT` | `NOT NULL DEFAULT '{}'` | 预格式化的展示摘要（金额串/币种/分类/账户/标的） |

**索引与兼容规则**：
- 新增索引：`CREATE INDEX IF NOT EXISTS idx_im_pending_actions_user_status ON im_pending_actions(user_id, status, expires_at);`
- 迁移回填：对 `V067` 升级前已存在且 `consumed_at IS NOT NULL` 的历史行，在迁移末尾执行 `UPDATE im_pending_actions SET status = 'confirmed' WHERE consumed_at IS NOT NULL AND status = 'pending';`。
- 同步更新全量基准脚本 `backend/sql/migration.sql` 与 `backend/sql/migration_postgres.sql`（遵循 `check_migration_versions.sh` 与 `check_db_contract.sh` 双方言对齐门禁）。

---

## 4. 全量写入提案与双通道确认引擎

### 4.1 允许提案的工具白名单与动作映射

当绑定/实例处于 `query+confirm` 且 `privacy_mode != AI_PRIVACY_RATIO_ONLY` 时，AI Runtime 按以下白名单额外暴露 3 个 `propose_*` 工具（其对应的 `confirm_*` 工具保持 `internal_only = true`，**绝不暴露给 LLM**）：

| 提案工具（对 LLM 可见） | `action_type` | 内部确认工具（`internal_only`） | 关键展示与校验字段 |
| :--- | :--- | :--- | :--- |
| `propose_daily_expense` | `daily_expense` | `confirm_proposed_expense` | `type`、`amount`、`date`、`category_id`、`asset_id`、`note` |
| `propose_transfer` | `transfer` | `confirm_proposed_transfer` | `from_asset_id`、`to_asset_id`、`amount`、`fee`、`transfer_date`、`note` |
| `propose_transaction` | `transaction` | `confirm_proposed_transaction` | `asset_id`、`transaction_type`、`quantity`、`price`、`amount`、`fee`、`transaction_date` |

> **边界说明**：`propose_update_*` 与 `propose_delete_*`（删改历史账目）在 IM 渠道**暂不开放**，避免自然语言歧义误改历史账本与触发快照大面积重建。

### 4.2 多草案捕获与 ADR-006 精度闭环

改造 [im_bot_usecases.c](../../backend/src/application/ai/im_bot_usecases.c) 中的 `im_propose_capture_t` 与 `im_on_tool_result()`：
1. **单轮多草案**：支持单轮最多捕获 `IM_MAX_DRAFTS_PER_TURN = 5` 条提案（例如用户一次发“早饭 15，午饭 32”），按顺序各自生成独立 8 位短码（alphabet 保持 `ABCDEFGHJKLMNPQRSTUVWXYZ23456789`）。
2. **消除 `double` 精度回退**：
   - 删除 `im_on_tool_result()` 中 `csilk_json_get_number(res, "amount")` 回退分支与 `im_instance_gateway_confirm()` 中 `snprintf("%.2f", amount_val)`。
   - 所有 `propose_*` 工具均由 `ai_tool_propose_finalize()` 输出 `draft_args_json`；捕获与确认链路直接以原始 `draft_args_json` 反序列化传递，金额回执直接读取字符串字段（或经 `decimal_from_string` + `decimal_to_string` 格式化），严格符合 ADR-006。
3. **高风险交易二次提示**：对于 `action_type == "transaction"` 或单笔本币折算超过 `5000.00` 的 `transfer` / `daily_expense`，回复摘要明确列出资产名称、数量、单价、总金额与手续费，并附加“如不确定细节可在 App 中核对后确认”。

### 4.3 IM 文本指令协议与统一确认 Usecase

网关与后端共同识别以下前置控制指令（**不经过 LLM**，解析优先级高于对话）：

| 指令语法（大小写不敏感） | 别名 | 语义 |
| :--- | :--- | :--- |
| `确认 <8位码>` | `/confirm <8位码>` | 调用统一确认端点落账 |
| `取消 <8位码>` | `/cancel <8位码>` | 将对应 `pending` 草案置为 `cancelled` 并销毁对应 nonce |
| `待确认` | `/pending` | 查询当前渠道用户未过期且处于 `pending` 的草案列表 |

**统一后端确认链路（抽离至独立文件 `im_bot_confirm_usecases.c`，控制单文件 `< 800` 行）**：
- `im_bot_usecase_confirm_action(pool, user_id, platform_opt, im_user_id_opt, code, overrides_json, &reply, &err_code, err, cap)`：
  1. 校验用户与渠道能力档仍为 `query+confirm`（若用户在草案生成后切回 `readonly`，立即拒绝）。
  2. 查询 `im_pending_actions`（必须满足 `user_id == actor`、`status == 'pending'`、`consumed_at IS NULL`、`expires_at > now`；IM 通道额外校验 `platform` 与 `im_user_id` 一致，防止跨渠道冒领）。
  3. 取草案锁定的 `ledger_id`（若 `<= 0` 回退用户默认账本），校验 `ledger_get_user_role()` 为 `owner` 或 `editor`。
  4. **通道分支**：
     - **IM 确认**（`overrides_json == NULL`）：禁止修改参数，直接将 `args_json + draft_token` 传入 `ai_tool_dispatch_parsed(ctx, confirm_tool, args)`（内部完成 HMAC 校验、`ai_consumed_nonces` 消费及保存点落账）。
     - **App 确认并微调**（仅 JWT+CSRF 登录用户可用）：白名单合并可编辑字段（如 `category_id`、`asset_id`/`from_asset_id`/`to_asset_id`、`amount`、`date`/`transaction_date`、`note`），先消耗原 `draft_token` 对应的 nonce 防止旧码重放，再以服务端身份为当前已鉴权用户签发一次性 bound token 并立刻调用 `confirm_tool` 落账。
  5. 执行成功后原子更新 `im_pending_actions SET status='confirmed', consumed_at=? WHERE code=? AND user_id=? AND status='pending' AND consumed_at IS NULL`；若更新影响行数为 0（并发双花），依赖数据库事务回滚本次落账并返回 `1004 conflict`。

---

## 5. 图片 / 小票 OCR 直出草案管线

### 5.1 复用共享视觉 OCR 核心

重构 [receipt_usecases.c](../../backend/src/application/import_export/receipt_usecases.c)，将 `receipt_scan_execute_json()` 中的核心识别与规则匹配逻辑抽离为可同步复用的应用服务函数（供异步扫码任务与 IM 后台任务共享，消除重复逻辑）：

```c
int receipt_scan_extract_structured(csilk_db_pool_t* pool,
                                    int64_t          user_id,
                                    int64_t          ledger_id,
                                    const char*      image_data_uri,
                                    const char*      model_override,
                                    const char*      provider_override,
                                    csilk_json_t**   out_receipt,
                                    char*            err_buf,
                                    size_t           err_cap);
```

该方法保留完整的 `ai_vision_call_structured` 调用、`ai_mask_pii_text` 脱敏、`mf_category_repo_find_by_name` 分类映射与 `mf_import_rule_list` 规则命中逻辑；并将识别结果中的金额统一规范为十进制字符串 `amount_str`。

### 5.2 IM 媒体安全契约与 OCR → 草案流转

1. **后端媒体入参约束**：
   - `/api/gateway/im/.../chat` 与 `/api/im/:platform/chat` 新增可选字段 `image_data_uri`（与 `message` 至少存在其一，支持图文附言）。
   - **严禁后端直接拉取 IM 传入的远端 URL**（杜绝 SSRF）。图片必须由网关下载后以 `data:image/(jpeg|png|webp);base64,...` 传入后端。
   - 后端控制器/用例强制校验：前缀白名单（仅 `jpeg`/`png`/`webp`）、Base64 解码体积 `<= 4 MiB`、二进制头魔数匹配（`FF D8 FF` / `89 50 4E 47` / `52 49 46 46 .. 57 45 42 50`），校验不通过直接返回 `1002`。
2. **后台任务处理（`im_bot_ocr_usecases.c`）**：
   - 门禁：若 `capability != "query+confirm"` 或 `privacy_mode == AI_PRIVACY_RATIO_ONLY`，不调用视觉模型，直接返回提示（"当前为只读模式，请在设置开启对话记账或回 App 扫描小票"）。
   - 调用 `receipt_scan_extract_structured()` 获取 `{ date, amount_str, type, category_id, category_name, counterparty, description, currency }`。
   - 解析扣款账户：若附言 `message` 提及账户/资产关键字，优先匹配账本内有写权限的资金资产；否则选取用户默认资金账户（最近使用或首个非归档现金/银行资产）。若找不到可用账户或识别金额 `<= 0`，返回错误指引而不写坏账。
   - 组装参数调用 `ai_tool_dispatch_parsed(ctx, "propose_daily_expense", args)`，复用完整 Policy 与 HMAC 签名逻辑生成 `draft_token` 并写入 `im_pending_actions`（`source = 'receipt_ocr'`，TTL = 600s，留出更多时间供用户核对或跳 App 修改）。
   - 回复示例：
     > 已识别小票草案（置信度 95%）：
     >
     > 支出 `¥68.50` · 餐饮美食 · 招行储蓄卡
     >
     > 日期：2026-12-16 · 商户：星巴克
     >
     > 回复 `确认 A7K2M9PQ` 记账，或 `取消 A7K2M9PQ`（10 分钟有效）
     >
     > App 编辑确认：`https://.../settings?tab=im&confirm=A7K2M9PQ`（仅当配置 `MINEFOLIO_PUBLIC_URL` 时附带）

### 5.3 QQ 与微信 iLink 网关媒体适配

- **QQ OneBot v11（[gateway/adapters/onebot.js](../../gateway/adapters/onebot.js)）**：
  - 兼容 OneBot v11 两种消息格式：`Array.isArray(event.message)` 段数组（提取 `type === 'text'` 与 `type === 'image'` 的 `data.url`）及纯字符串 `[CQ:image,file=...,url=...]`。
  - 新增 `gateway/lib/media.js`：使用 Node 内置 `fetch` 拉取图片（15s 超时、流式字节计数上限 4 MiB、只允许 `http:`/`https:`、默认屏蔽云元数据 IP `169.254.169.254` 等高危内网段，并允许通过 `ONEBOT_MEDIA_ALLOW_PRIVATE=1` 放行同宿主机/Docker 内网 NapCat）。
- **微信 iLink（[gateway/ilink/monitor.js](../../gateway/ilink/monitor.js) & [client.js](../../gateway/ilink/client.js)）**：
  - 将 `extractMessageText(msg)` 升级为 `extractMessageContent(msg)`：除保留 `type === 1`（文字）与 `type === 3`（语音文本）外，识别图片消息项（`type === 2` / `image_item`），经 `client.downloadImage(item)` 拉取媒体并基于 Node 内置 `crypto` 完成解密与魔数校验后转为 `image_data_uri`。
  - 若单条消息下载/解密失败或超限，向用户礼貌提示失败原因并继续消费后续消息，不触发 `IlinkSessionExpiredError` 导致进程退出。

---

## 6. 网关鉴权收口与 HTTP API 契约

### 6.1 网关鉴权统一（解决长效凭证痛点）

在原有 `/api/gateway/im/instances/*` 基础上，新增面向非 iLink 绑定渠道（QQ 等）的托管路由，全部受 `gateway_auth_check`（`X-Gateway-Token` 恒定时间比对）保护：

| 端点 | 方法 | 鉴权 | 职责 |
| :--- | :--- | :--- | :--- |
| `/api/gateway/im/bindings/:platform/bind` | `POST` | `X-Gateway-Token` + body `bind_token` | 校验一次性 300s `im_bind` JWT 并消费 nonce，建立 `(platform, im_user_id) -> mf_user_id` 绑定 |
| `/api/gateway/im/bindings/:platform/chat` | `POST` | `X-Gateway-Token` | 接收 `{ im_user_id, message?, image_data_uri? }`，后端查 `im_bot_bindings` 鉴权并提交异步任务 |
| `/api/gateway/im/bindings/:platform/confirm` | `POST` | `X-Gateway-Token` | 接收 `{ im_user_id, code }`，校验 `scope=='query+confirm'` 后执行确认落账 |
| `/api/gateway/im/bindings/:platform/cancel` | `POST` | `X-Gateway-Token` | 接收 `{ im_user_id, code }`，取消待确认草案 |
| `/api/gateway/im/bindings/:platform/pending` | `GET` | `X-Gateway-Token` | 查询当前渠道用户的未过期 `pending` 草案列表 |
| `/api/gateway/im/bindings/tasks/:id` | `GET` | `X-Gateway-Token` | 轮询 `im_chat` 异步任务结果（带 `platform`、`im_user_id` 归属校验） |

**网关侧行为（[gateway/index.js](../../gateway/index.js)）**：
- 若配置了 `MINEFOLIO_GATEWAY_TOKEN`，网关默认走 `/api/gateway/im/bindings/*`，**不再依赖每用户 365 天 JWT 与 `im_bindings.json` 缓存**；用户在 App 解绑或切换 `readonly` 后即时生效。
- 若未配置 `MINEFOLIO_GATEWAY_TOKEN`（如本地 CLI 开发测试），自动回退旧 `/api/im/:platform/*`（同时为 `/api/im/:platform/*` 补充 `/confirm`、`/cancel`、`/pending` 保持能力对齐）。

### 6.2 App / Web 用户态端点（JWT + CSRF）

| 端点 | 方法 | 鉴权 | Request / Response 契约 |
| :--- | :--- | :--- | :--- |
| `/api/im/bindings/capability` | `PUT` | JWT + CSRF | Req: `{"platform":"qq","im_user_id":"12345","scope":"query+confirm"}`；Res: `200` 更新后绑定对象 |
| `/api/im/pending-actions` | `GET` | JWT | Query: `?status=pending&platform=...`；Res: 含 `code, action_type, source, ledger_id, summary, args, expires_at` |
| `/api/im/pending-actions/:code/confirm` | `POST` | JWT + CSRF | Req: `{ "overrides": { "category_id": 12, "amount": "68.50" } }`（可选）；Res: `{ "reply": "...", "record_id": 901 }` |
| `/api/im/pending-actions/:code/cancel` | `POST` | JWT + CSRF | Req: `{}`；Res: `{ "code": "...", "status": "cancelled" }` |

### 6.3 平台可扩展性设计

- 后端将 `im_platform_valid()` 重构为平台元数据表（初期注册 `"qq"`、`"wechat"`），使新增 `"telegram"` / `"feishu"` 时只需追加 1 行注册项及独立适配器，无需改写确认引擎与存储模型。
- 网关 `gateway/index.js` 返回结构化响应给适配器（`{ reply, pendingActions?: [...] }`，旧调用方兼容读取纯字符串或辅助函数），便于未来 Telegram Inline Keyboard / 飞书交互卡片直接渲染确认按钮。

---

## 7. 前端管理与 App 深链确认体验

1. **深链路由注册（[copilot-links.ts](../../frontend/src/utils/copilot-links.ts)）**：
   - 在 `resolveInternalLink()` 白名单增加 `minefolio://im-pending?code=<8-CHAR>`（正则 `^[A-Z0-9]{8}$` 严格校验）。
   - 解析到桌面端 `/settings?tab=im&confirm=<8-CHAR>`、移动端 `/m/settings?tab=im&confirm=<8-CHAR>`。
2. **绑定能力开关与待确认队列（[ImBotSettings.vue](../../frontend/src/components/settings/ImBotSettings.vue) & `SettingsMobile.vue`）**：
   - 已绑定账号表格增加与 iLink 一致的 `readonly` ↔ `query+confirm` 开关及风险提示弹窗，调用 `PUT /api/im/bindings/capability`。
   - 新增 **待确认记账草案面板（`ImPendingActionsPanel.vue` + `ImPendingEditDrawer.vue`）**：
     - 展示来源徽标（对话提案 / 小票 OCR）、动作类型（收支 / 转账 / 投资交易）、剩余倒计时与核心摘要。
     - 支持点击“编辑并确认”修改分类、账户、金额（字符串输入）、日期或备注后提交，或直接“一键确认 / 取消”。
     - 确认成功后派发 `minefolio:data-updated` 事件刷新余额与流水视图。
3. **国际化与类型约束**：
   - 同步更新 `docs/openapi/openapi.yaml` / `openapi.json` 并运行 `npm --prefix frontend run openapi:types`。
   - 所有新增文案完整补齐 `zh-CN` 与 `en-US`（`settings.ts`），严格通过 `no-explicit-any` 与零硬编码中文检查。

---

## 8. 安全边界与风控矩阵

| 风险点 | 防护机制 |
| :--- | :--- |
| **短码暴力枚举 / 重放** | 32 字符集 8 位随机熵（`> 10^12` 空间，仅 5–10 分钟有效）；`/confirm` 接口施加严格限流（单用户/渠道每分钟 `<= 10` 次）；`im_pending_actions.consumed_at` 原子 CAS + `ai_consumed_nonces` 持久化双重防重放 |
| **越权 / 跨用户 / 跨渠道确认** | IM 确认校验 `(platform, im_user_id)` 与草案一致；App 确认校验 JWT `user_id`；`draft_token` HMAC 本身绑定 `user_id + session_id + args_hash` |
| **Prompt 注入绕过确认** | 所有 `confirm_proposed_*` 保持 `internal_only` 不进 LLM 工具列表；保留 `im_strip_draft_tokens()` 剥离文本中意外出现的 `mf_v2.` 令牌；`确认`/`取消` 指令在进 LLM 前截断直达业务层 |
| **权限漂移与隐私模式** | 提案与确认两阶段均重新校验账本 `owner`/`editor` 角色与 `account_permissions` 写入权限；`AI_PRIVACY_RATIO_ONLY` 强制关闭 `propose_*` 与图片 OCR |
| **媒体 SSRF 与内存 DoS** | 后端只接受 `data:image/(jpeg\|png\|webp);base64,...` 且解码上限 `4 MiB` + 魔数校验；网关拉图限 15s 超时、屏蔽元数据内网 IP；OCR 与 chat 共用 `async_tasks` 并发与队列上限控制 |
| **敏感凭证泄漏** | `MINEFOLIO_GATEWAY_TOKEN` 走 `config_secret_get("GATEWAY_TOKEN")` 启动校验与恒定时间比对；日志经 `redactLogText()` 脱敏；Base64 图像缓冲区在任务清理时 `explicit_bzero` |

---

## 9. 分阶段实施路线与验证门禁

| 阶段 | 核心交付内容 | 主要涉及文件（均严格 `< 800` 行） | 阶段验收标准 |
| :--- | :--- | :--- | :--- |
| **M1：后端全量提案底座与网关鉴权统一** | `V067` 双方言迁移 + 仓储方法；`im_bot_usecases.c` 支持 3 类 `propose_*` 多草案与 ADR-006 字符串格式化；拆出 `im_bot_confirm_usecases.c`；新增 `/api/gateway/im/bindings/*`、`/api/im/bindings/capability`、`/api/im/pending-actions*` | `V067__im_pending_actions_v2.sql`、`im_bot_repo_impl.{h,c}`、`im_bot_usecases.c`、`im_bot_confirm_usecases.c`、`im_bot_controller.c`、`openapi.yaml` | `check_migration_versions.sh`、`check_db_contract.sh`、`check_openapi_contract.sh`、`run_isolated.sh unit`（ASan+UBSan）与 SQLite/PG 集成测试全绿 |
| **M2：图片 OCR 管线与 QQ/iLink 媒体适配** | 抽取 `receipt_scan_extract_structured()`；新增 `im_bot_ocr_usecases.c`（图像校验 + OCR→`propose_daily_expense`）；升级 `gateway/index.js`、`gateway/lib/media.js`、`adapters/onebot.js`、`ilink/{monitor,client}.js` | `receipt_usecases.{h,c}`、`im_bot_ocr_usecases.{h,c}`、`gateway/index.js`、`gateway/lib/media.js`、`gateway/adapters/onebot.js`、`gateway/ilink/{monitor,client}.js` | 后端 Mock Vision 单测 + 媒体魔数/SSRF/大小越界测试全过；`npm --prefix gateway test` 新增图片与 `X-Gateway-Token` 路由测试全绿 |
| **M3：前端管理与深链微调确认** | 更新 `api/im.ts`、`useImBotSettings.ts`、`ImBotSettings.vue`、`ImPendingActionsPanel.vue`、`ImPendingEditDrawer.vue`、`copilot-links.ts`、`SettingsMobile.vue` 与 `zh-CN`/`en-US` 词条 | `frontend/src/api/im.ts`、`frontend/src/composables/useImBotSettings.ts`、`frontend/src/components/settings/*`、`frontend/src/utils/copilot-links.ts`、`frontend/src/locales/*` | `npm --prefix frontend run check`（typecheck/lint/format:check/test/build/build:mobile）全绿，`0` explicit `any`，`0` 硬编码中文 |
| **M4：全量回归与运维文档同步** | 更新 `gateway/README.md`、`docs/design/im-bot-integration-guide.md`、`docs/architecture.md`、`CHANGELOG.md`；补充多服务 Compose 示例 | `gateway/README.md`、`docs/design/im-bot-integration-guide.md`、`docs/architecture.md`、`CHANGELOG.md` | `./scripts/verify.sh --all` 与 `test_gateway.sh` / `test_im_bot.sh` / `test_im_bot_instance.sh` 全量通过 |

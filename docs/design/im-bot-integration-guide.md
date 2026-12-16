# 接入操作手册 — QQ / 微信机器人查账与双通道记账确认

> 后端统一 IM 引擎（`V027` + `V035` + `V039` + `V067`）、零依赖网关（`gateway/`）及桌面/移动端待确认管理 UI 均已就绪。
> 默认保持 `readonly`（安全只读查账），可在 App「设置 -> IM 机器人」按绑定账号或 iLink 实例显式开启 `query+confirm` 对话/小票记账与短码确认。

## 0. 架构与数据流

```
QQ (NapCat / OneBot v11) ──┐
                           ├──► 网关 (Node >= 18, gateway/)
微信 (iLink 独立实例) ─────┘      ├─ 文本与控制指令: 确认/取消/待确认
                                  └─ 图片媒体下载/AES解密/SSRF校验 -> Base64 Data URI
                                         │
                                         ▼ (X-Gateway-Token 托管路由，无需每用户定时刷新绑定码)
                        后端 /api/gateway/im/{bindings,instances}/*
                                  ├─ readonly: 仅只读工具白名单
                                  ├─ query+confirm: AI 提案 (收支/转账/投资交易) + OCR 小票草案
                                  └─ im_pending_actions (V067, 5-10 min 一次性短码)
                                         ▲
                                         │ App/Web 双通道互斥确认 + 参数微调
                        App「IM 机器人」待确认队列 / minefolio://im-pending?code=XXXXXXXX
```

**接入顺序**：① 配好后端 `MINEFOLIO_GATEWAY_TOKEN` → ② 启动 `onebot` / `ilink` 网关 → ③ App 生成 5 分钟绑定码（或扫码创建 iLink 实例）→ ④ 私聊完成绑定 → ⑤ 按需切换 `query+confirm` 并开启双通道记账确认。

## 1. 后端配置与验证

```bash
cd backend
export MINEFOLIO_DB_DRIVER=sqlite
export MINEFOLIO_DB_DSN=/data/minefolio.db
export MINEFOLIO_JWT_SECRET="<strong-random-secret>"
export MINEFOLIO_GATEWAY_TOKEN="<strong-gateway-shared-secret>"
export MINEFOLIO_PUBLIC_URL="https://finance.example.com"   # 可选：在 IM 草案回复中附带 App 微调深链
./build/minefolio
```

验证绑定状态接口：
```bash
curl -s http://localhost:8080/api/im/bindings -H "Authorization: Bearer <你的App登录token>"
```

## 2. 网关鉴权收口（`X-Gateway-Token` 托管模式 vs 旧模式）

1. **推荐模式（已解决长效凭证刷新问题）**：
   - 在网关侧配置 `MINEFOLIO_GATEWAY_TOKEN`（与后端一致）后，`gateway/index.js` 自动走 `/api/gateway/im/bindings/:platform/*`（以及 iLink 的 `/api/gateway/im/instances/*`），通过 `X-Gateway-Token` 头向后端鉴权，并携带 `{ im_user_id }` 由后端按 `im_bot_bindings` 映射目标用户与 `scope` / `enabled` 状态。
   - 无需再在 `im_bindings.json` 缓存 365 天用户 JWT 或轮询刷新 300s 绑定码；用户在 App 解绑、停用或切回 `readonly` 后即时生效。
2. **兼容模式**：
   - 若未设置 `MINEFOLIO_GATEWAY_TOKEN`（如单人 CLI 快速验证），`gateway/index.js` 自动回退 `/api/im/:platform/*`（保留 `/bind`、`/bind-auth`、`/chat`、`/confirm`、`/cancel`、`/pending` 与 `/tasks/:id`）。

## 3. App「IM 机器人」管理与双通道确认

位置：`frontend/src/components/settings/ImBotSettings.vue`、`ImPendingActionsPanel.vue`、`ImPendingEditDrawer.vue` 与 `SettingsMobile.vue`。

- **能力档切换（`PUT /api/im/bindings/capability`）**：
  - 所有绑定默认创建为 `readonly`（安全只读）；可在「已绑定平台账号」表格按账号开启 `query+confirm`，或随时一键切回 `readonly`。
- **待确认草案队列与微调确认（`/api/im/pending-actions*`）**：
  - 统一展示来自 QQ/微信「对话提案（`chat`）」与「小票识别（`receipt_ocr`）」的待确认草案（含剩余倒计时与摘要）。
  - 支持直接确认、取消或点击「编辑并确认」微调金额（十进制字符串）、分类、账户、日期或备注后提交；服务端原子 CAS 消费同一 `im_pending_actions` 锁，防止与 IM 端短码重复落账。
- **深链直达**：支持 `/settings?tab=im&confirm=<8位码>`（Web）及移动端 `minefolio://im-pending?code=<8位码>`。

## 4. IM 控制指令与小票 OCR 记账

开启 `query+confirm`（且隐私模式非 `ratio_only`）后：
- **自然语言提案**：支持单轮最多 5 条提案，覆盖 **日常收支（`daily_expense`）**、**账户转账（`transfer`）**、**投资交易（`transaction`）**；历史删改工具依然禁用。
- **图片小票 / 支付截图直出草案**：
  - QQ OneBot (`adapters/onebot.js`) 与微信 iLink (`ilink/monitor.js`) 自动识别图片消息（含图文附言），经 `gateway/lib/media.js` 下载/AES 解密并校验魔数（JPEG/PNG/WebP，`<= 4 MiB`，屏蔽元数据/高危内网 IP）后以 `image_data_uri` 传给后端 `im_bot_ocr_usecases.c`，生成 `source='receipt_ocr'` 的 10 分钟待确认草案。
- **IM 前置控制指令（不经过 LLM）**：
  - `确认 <8位码>` 或 `/confirm <8位码>`：按草案参数落账。
  - `取消 <8位码>` 或 `/cancel <8位码>`：作废草案及对应一次性 nonce。
  - `待确认` 或 `/pending`：列出当前账号未过期的待确认草案。

## 5. QQ / 微信网关接入与多服务 Compose 示例

### 5.1 关键环境变量

- QQ（OneBot v11 / NapCat）：`ONEBOT_WS_URL`、`ONEBOT_API_URL`、`ONEBOT_ACCESS_TOKEN`、`MINEFOLIO_GATEWAY_TOKEN`；若 NapCat 与网关同处 Docker 内网或宿主机，可按需设置 `ONEBOT_MEDIA_ALLOW_PRIVATE=1` 允许私有地址拉图。
- 微信（iLink 独立实例）：`MINEFOLIO_API`、`MINEFOLIO_GATEWAY_TOKEN`、`ILINK_STATE_DIR`。

### 5.2 Docker Compose 多服务编排参考（`minefolio` + `napcat` + `gateway`）

```yaml
services:
  minefolio:
    image: minefolio:latest
    environment:
      MINEFOLIO_DB_DRIVER: sqlite
      MINEFOLIO_DB_DSN: /data/minefolio.db
      MINEFOLIO_JWT_SECRET: ${MINEFOLIO_JWT_SECRET}
      MINEFOLIO_GATEWAY_TOKEN: ${MINEFOLIO_GATEWAY_TOKEN}
      MINEFOLIO_PUBLIC_URL: ${MINEFOLIO_PUBLIC_URL}
    ports: ["8080:8080"]

  napcat:
    image: mlikiowa/napcat:latest
    restart: unless-stopped

  onebot-gateway:
    build: ./gateway
    command: ["npm", "run", "onebot"]
    environment:
      MINEFOLIO_API: http://minefolio:8080
      MINEFOLIO_GATEWAY_TOKEN: ${MINEFOLIO_GATEWAY_TOKEN}
      ONEBOT_WS_URL: ws://napcat:3001
      ONEBOT_API_URL: http://napcat:3001
      ONEBOT_ACCESS_TOKEN: ${ONEBOT_ACCESS_TOKEN}
      ONEBOT_MEDIA_ALLOW_PRIVATE: "1"
    depends_on: [minefolio, napcat]

  ilink-gateway:
    build: ./gateway
    command: ["npm", "run", "ilink"]
    environment:
      MINEFOLIO_API: http://minefolio:8080
      MINEFOLIO_GATEWAY_TOKEN: ${MINEFOLIO_GATEWAY_TOKEN}
      ILINK_STATE_DIR: /data/ilink-state
    depends_on: [minefolio]
```

## 6. 安全边界

- **短码防重放**：8 位大写字母数字随机码（5–10 分钟 TTL），服务端 `consumed_at` 原子 CAS + `ai_consumed_nonces` 持久化双重防重放。
- **防 SSRF 与 DoS**：后端仅接收 `data:image/(jpeg|png|webp);base64,...` 且解码体积严格 `<= 4 MiB` + 头魔数校验，绝不在后端直接请求外部图片 URL。
- **权限一致性**：提案与确认阶段均校验 `scope == 'query+confirm'`、目标账本 `owner`/`editor` 角色与 `account_permissions` 写入权限。

## 7. 待实现项清单（均已收口）

- [x] P1 网关核心 `gateway/`（Node >= 18，含 OneBot v11 / iLink 媒体与控制指令适配器）
- [x] P1 网关统一凭证鉴权（`X-Gateway-Token` + `/api/gateway/im/bindings/*`，替代长效 JWT 刷新）
- [x] P3 App「IM 机器人」能力开关、待确认队列微调与 `minefolio://im-pending` 深链确认
- [x] 运维：多服务 Compose 编排示例（`minefolio` + `napcat` + `onebot-gateway` + `ilink-gateway`）

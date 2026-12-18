# Minefolio IM 网关 (gateway/)

桥接 QQ (OneBot v11) / 微信 (iLink) 消息、控制指令与小票图片到 Minefolio 后端 `/api/gateway/im/*`（及兼容 `/api/im/*`）。**零外部运行时依赖**，仅使用 Node ≥ 18 内置 API（`fetch`、`crypto` 等）。

## 文件

| 文件 | 职责 |
|------|------|
| `index.js` | 网关核心：`handleImMessage()`、控制指令分发（`确认`/`取消`/`待确认`）、`MINEFOLIO_GATEWAY_TOKEN`（`X-Gateway-Token` 托管模式）与兼容用户 JWT 模式、`formatPendingListReply` |
| `lib/media.js` | 零依赖媒体与命令解析工具：OneBot 消息段/CQ 码解析、`http/https` SSRF 防护、4 MiB 流式下载上限、JPEG/PNG/WebP 头魔数校验 |
| `cli.js` | CLI 模拟 IM 用户，跑通「绑定 → 查账 → 记账提案/确认」闭环 |
| `adapters/onebot.js` & `onebot-server.js` | QQ OneBot v11 适配器（支持私聊文本 + 图片小票下载识别） |
| `ilink/{server,runner,monitor,client,api,state}.js` | 微信 iLink 用户级独立实例监督与长轮询循环（文本、语音、AES-128-ECB 图片下载解密与控制指令） |

## 数据流

```
QQ (NapCat/OneBot) / 微信 (iLink) / cli.js
   ├─ /bind <code>                      → POST .../bind
   ├─ 确认 <8位码>  (/confirm <码>)     → POST .../confirm
   ├─ 取消 <8位码>  (/cancel <码>)      → POST .../cancel
   ├─ 待确认        (/pending)          → GET  .../pending
   └─ 文本 / [图片] (Data URI <= 4MiB)  → POST .../chat { message?, image_data_uri? }
                                              │
                                              ▼
backend (/api/gateway/im/{bindings,instances}/* 或兼容 /api/im/:platform/*)
```

## 网关鉴权模式

1. **托管网关模式（推荐，`MINEFOLIO_GATEWAY_TOKEN`）**：
   - 设置 `MINEFOLIO_GATEWAY_TOKEN` 后，`gateway/index.js` 通过 `X-Gateway-Token` 请求 `/api/gateway/im/bindings/:platform/{bind,chat,confirm,cancel,pending}`，后端查 `im_bot_bindings` 解析 `user_id`、`scope` 与 `enabled`，无需维护每用户绑定码缓存或定时刷新。
2. **兼容直连模式（未设 `MINEFOLIO_GATEWAY_TOKEN`）**：
   - 回退至 `/api/im/:platform/*`（保留 `/bind`、`/bind-auth`、`/chat`、`/confirm`、`/cancel`、`/pending` 与 `im_bindings.json` 缓存）。

## 最小闭环（CLI）

```bash
./backend/build/minefolio
APP_TOKEN=$(curl -s -X POST -H 'Content-Type: application/json' \
  http://localhost:8080/api/auth/login -d '{"username":"u","password":"p"}' | jq -r .data.token)
BIND=$(curl -s -X POST -H "Authorization: Bearer $APP_TOKEN" \
  http://localhost:8080/api/im/bindings/token | jq -r .data.bind_token)

node gateway/cli.js qq 12345 "$BIND" "/bind $BIND"
node gateway/cli.js qq 12345 "$BIND" "我最近一个月花了多少"
```

## QQ OneBot 网关

```bash
cd gateway
export MINEFOLIO_API=http://localhost:8080
export MINEFOLIO_GATEWAY_TOKEN=<与后端一致的网关令牌>
export ONEBOT_WS_URL=ws://127.0.0.1:3001
export ONEBOT_API_URL=http://127.0.0.1:3001
export ONEBOT_ACCESS_TOKEN=...
# 若 NapCat 位于 Docker 内网或本机回环地址，允许拉取图片 URL：
export ONEBOT_MEDIA_ALLOW_PRIVATE=1
npm run onebot
```

> 默认策略在拉取 QQ 图片 URL 时屏蔽云元数据（`169.254.169.254`）及高危私有网段；同机/Docker 内网部署 NapCat 请显式开启 `ONEBOT_MEDIA_ALLOW_PRIVATE=1`。

## 微信 iLink 独立实例 (`ilink-server.js`)

每个 Minefolio 用户可在 App「设置 -> IM 机器人」创建 1 个独立的 iLink 微信机器人实例（默认 `readonly`，可按需切换 `query+confirm`）：

- 开启 `query+confirm` 后，支持：
  1. **自然语言提案**：收支（`daily_expense`）、转账（`transfer`）、证券交易（`transaction`），单轮最多返回 5 条待确认短码；
  2. **图片小票 / 支付截图**：`ilink/monitor.js` 拉取并经 `client.downloadImage()` 解密校验后送往后端视觉 OCR，直接生成 10 分钟待确认草案；
  3. **指令控制与 App 深链**：支持微信回复 `确认 <8位码>` / `取消 <8位码>` / `待确认`；若后端配置了 `MINEFOLIO_PUBLIC_URL`，小票草案回复将附带 `/settings?tab=im&confirm=<8位码>` 编辑确认链接。

### 常用环境变量

| 变量 | 默认 | 说明 |
|------|------|------|
| `MINEFOLIO_API` | `http://localhost:8080` | 后端地址 |
| `MINEFOLIO_GATEWAY_TOKEN` | 必填（iLink）/ 可选（OneBot 托管模式） | 与后端 `MINEFOLIO_GATEWAY_TOKEN` 一致 |
| `ONEBOT_MEDIA_ALLOW_PRIVATE` | `0` | 设 `1` 允许从内网/本机 NapCat 拉取 QQ 图片 |
| `ILINK_STATE_DIR` | `gateway/.ilink-state` | 实例凭证与游标目录（`0700`/`0600`） |
| `ILINK_SUPERVISOR_POLL_MS` | `5000` | 实例对账间隔（ms） |
| `ILINK_HTTP_TIMEOUT_MS` | `45000` | iLink 长轮询请求超时（ms） |
| `ILINK_MAX_QUEUE` | `8` | 每实例串行队列上限 |
| `ILINK_REPLY_CHUNK` | `1800` | 长回复分片长度 |
| `ILINK_MAX_INSTANCES` | `20` | 最大并发实例子进程数 |

## 网关单测与覆盖率

```bash
npm --prefix gateway test            # 全量测试（含媒体 SSRF/重定向/流式限制、AES 解密、iLink 凭证隔离与控制指令）
npm --prefix gateway run test:security
npm --prefix gateway run test:coverage
```

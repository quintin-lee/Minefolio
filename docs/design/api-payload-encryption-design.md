# Minefolio 全接口数据加密传输技术方案

- **状态**：待评审（Draft）
- **日期**：2026-12-05
- **适用范围**：`frontend/src/utils/{http,crypto,payload-crypto,rsa-oaep,aes-gcm}.ts`、`frontend/src/api/ai.ts`、`backend/src/main.c`、`backend/src/config/key_manager.{h,c}`、`backend/src/middlewares/`、`backend/src/common/{request_body,sse}.{h,c}`、`backend/src/interfaces/http/controllers/`、`nginx/minefolio.conf`、`frontend/android/`
- **灰度开关**：`MINEFOLIO_API_ENCRYPTION=off | optional | required`（默认 `optional`）
- **零 `deps/csilk` 侵入约束**：本方案在不修改 `deps/csilk/**` 的前提下完整实现；上游框架增强通过独立 Issue 跟踪（见第 7 节）。

---

## 1. 背景、安全边界与选型对比

### 1.1 背景与安全边界

Minefolio 当前仅在登录/注册密码字段使用 `RSA-OAEP-SHA256` 加密，其余资产、持仓、交易流水、日常收支及 AI 对话等 `/api/*` 接口仍以明文 JSON 传输。为防止代理服务器、抓包工具（Charles/mitmproxy/DevTools Network）窥探业务明文并满足等保与合规要求，本方案在保留业务控制器零侵入的前提下实现全接口报文加密传输。

> **核心安全边界（MUST）**：应用层加密 **MUST NOT** 替代传输层 TLS 1.3（HTTPS）。在明文 HTTP 环境下，主动中间人可直接篡改前端静态资源或替换 `/api/auth/public-key` 响应公钥；公网生产环境 **MUST** 部署 HTTPS + HSTS + Android 禁明文策略，应用层加密作为纵深防御叠加其上（同时兼容内网纯 HTTP 降级调试）。

### 1.2 4 维技术选型对比

在引入全接口加密前，对 4 种主流架构在复杂度、运维成本、吞吐量及安全性与一致性四个维度进行量化对比：

| 维度 | 仅 HTTPS / TLS 1.3 | 纯 RSA-2048 整包加密 | **RSA-OAEP + 每请求 AES-256-GCM（推荐）** | ECDH 会话协商 + AES-256-GCM |
|:-----|:------:|:------:|:------:|:------:|
| **系统复杂度** | ⭐ 1/5（零业务代码改动） | ⭐⭐ 2/5（需分段加解密，190B 上限） | ⭐⭐⭐ 3/5（统一中间件 + Axios 拦截器） | ⭐⭐⭐⭐ 4/5（需服务端会话密钥状态同步） |
| **运维成本** | ⭐⭐ 2/5（需维护域名与 TLS 证书） | ⭐⭐ 2/5（进程内或环境变量管理密钥） | ⭐⭐ 2/5（复用现有 `/api/auth/public-key` + `kid`） | ⭐⭐⭐⭐ 4/5（多 Worker/重启需共享会话表） |
| **吞吐量** | 10,000+ req/s，P99 附加延迟 ≤ 0.3ms | < 150 req/s（20KB 载荷需 100+ 次 RSA 运算） | **2,500+ req/s，P99 附加延迟 ≤ 5ms**（100KB AES-GCM ≤ 0.2ms） | 4,000+ req/s，P99 附加延迟 ≤ 1.5ms |
| **安全性与一致性** | 传输链路加密，但终止代理与 DevTools 可见明文 | 无前向保密，大报文分片易受填充/重排攻击 | **每请求独立 256-bit DEK + 严格 AAD 绑定，天然防重放与篡改** | 具备前向保密，但会话失效恢复边界复杂 |

**选型结论**：采用 **TLS 1.3（公网强制）+ RSA-OAEP-SHA256 + 每请求 AES-256-GCM 混合信封（默认 `optional` 灰度模式）**。该方案直接复用 Minefolio 现有 OpenSSL `libcrypto` 与纯 TS `rsa-oaep.ts`，无跨进程会话状态依赖，可在单实例 C23 `csilk` 架构下稳定运行。

---

## 2. 总体加密架构（总-图-分）

### 2.1 端到端分层架构

本方案在前端网络出口（Axios + SSE `fetch`）、Nginx 反向代理与后端 `csilk` 中间件三层协同工作，使业务层 21 个领域控制器无需任何加解密代码即可透明处理密文。所有接口统一通过请求头承载会话密钥信封，请求体、敏感 Query 与流式帧均通过 `AES-256-GCM` 认证加密。

```mermaid
%%{init: {
  'theme': 'base',
  'themeVariables': {
    'background': '#2E3440',
    'primaryColor': '#81A1C1',
    'primaryBorderColor': '#4C566A',
    'primaryTextColor': '#ECEFF4',
    'secondaryColor': '#3B4252',
    'secondaryBorderColor': '#434C5E',
    'secondaryTextColor': '#D8DEE9',
    'lineColor': '#81A1C1',
    'textColor': '#ECEFF4',
    'mainBkg': '#3B4252',
    'nodeBorder': '#4C566A',
    'clusterBkg': '#2E3440',
    'clusterBorder': '#4C566A',
    'titleColor': '#ECEFF4',
    'edgeLabelBackground': '#3B4252',
    'nodeTextColor': '#ECEFF4'
  },
  'flowchart': {'htmlLabels': true, 'curve': 'basis'}
}}%%
graph TB
    subgraph client["fa:fa-desktop 客户端层 (Vue 3 / Capacitor)"]
        http_client["fa:fa-globe Axios 客户端<br/>http.ts"]
        sse_client["fa:fa-bolt AI SSE 客户端<br/>api/ai.ts"]
        web_crypto["fa:fa-lock WebCrypto AES-GCM<br/>(HTTPS / localhost)"]
        js_fallback["fa:fa-key 纯 JS 降级引擎<br/>rsa-oaep.ts + aes-gcm.ts"]
    end

    subgraph edge["fa:fa-shield-alt 传输与网关层"]
        nginx_tls["fa:fa-server Nginx TLS 1.3<br/>HSTS / SSE 无缓冲"]
    end

    subgraph backend["fa:fa-cogs C23 csilk 后端中间件层"]
        cors_mw["fa:fa-traffic-light CORS & 限流<br/>cors_middleware"]
        crypto_mw["fa:fa-lock 加解密中间件<br/>payload_crypto_middleware"]
        key_mgr["fa:fa-key 密钥管理器<br/>key_manager (dual-slot kid)"]
        nonce_cache["fa:fa-database 进程内 Nonce 表<br/>60s TTL / 上限 100k 条"]
        jwt_mw["fa:fa-user JWT & CSRF<br/>jwt_middleware"]
        mf_req_adapter["fa:fa-plug 请求体适配层<br/>common/request_body.{h,c}"]
        sse_wrap["fa:fa-envelope SSE 逐帧加密<br/>common/sse.c"]
        controllers["fa:fa-cogs 21 域控制器<br/>明文透明处理"]
    end

    http_client --> web_crypto
    http_client -. "非安全上下文降级" .-> js_fallback
    sse_client --> web_crypto
    sse_client -. "非安全上下文降级" .-> js_fallback
    web_crypto --> nginx_tls
    js_fallback --> nginx_tls
    nginx_tls --> cors_mw
    cors_mw --> crypto_mw
    crypto_mw --> key_mgr
    crypto_mw --> nonce_cache
    crypto_mw --> jwt_mw
    jwt_mw --> mf_req_adapter
    mf_req_adapter --> controllers
    controllers --> sse_wrap
    sse_wrap -. "X-Enc-Version: 1" .-> crypto_mw

    style web_crypto fill:#A3BE8C,stroke:#4C566A,color:#2E3440
    style js_fallback fill:#EBCB8B,stroke:#4C566A,color:#2E3440
    style crypto_mw fill:#81A1C1,stroke:#4C566A,color:#2E3440
```

### 2.2 分层拆解与量化指标

- **客户端加密层（[http.ts](file:///home/quintin/Data/source/c_cpp/Minefolio/frontend/src/utils/http.ts)、[crypto.ts](file:///home/quintin/Data/source/c_cpp/Minefolio/frontend/src/utils/crypto.ts)、[ai.ts](file:///home/quintin/Data/source/c_cpp/Minefolio/frontend/src/api/ai.ts)）**：
  - **组件职责**：统一拦截全部 Axios 请求与 AI SSE `fetch` 请求，生成每请求临时 256-bit `DEK`，分别加密 Query、JSON/二进制 Body 与解密响应。
  - **运行环境自适应**：在 HTTPS / `localhost` 环境 **MUST** 优先使用原生 `crypto.subtle`；在内网纯 `http://` 导致 `crypto.subtle === undefined` 时，按需动态 `import('./aes-gcm')` 与现有 [rsa-oaep.ts](file:///home/quintin/Data/source/c_cpp/Minefolio/frontend/src/utils/rsa-oaep.ts) 协同完成加密（零第三方密码库依赖），HTTPS 首屏零额外体积（`0 KB`）。
  - **性能指标**：客户端每请求加密开销 `≤ 2.5ms`（原生 WebCrypto），降级纯 JS 模式下 `≤ 12ms`（100KB 载荷）。
- **网关传输层（[nginx/minefolio.conf](file:///home/quintin/Data/source/c_cpp/Minefolio/nginx/minefolio.conf)）**：
  - **通信协议**：公网强制 `TLSv1.2 / TLSv1.3`（ALPN `h2`），SSE 路由保持 `proxy_buffering off` 与 `gzip off` 确保加密帧即时刷出。
  - **关键指标**：TLS 1.3 会话复用握手附加延迟 `0-RTT / 1-RTT ≤ 20ms`。
- **后端中间件与适配层（[backend/src/main.c](file:///home/quintin/Data/source/c_cpp/Minefolio/backend/src/main.c)、新增 `payload_crypto_middleware.c` 与 `common/request_body.{h,c}`）**：
  - **注册顺序（MUST）**：`recovery → logger → request_id → metrics → security_headers → rate_limit_auth → cors → payload_crypto_middleware → jwt → csrf → routes`。由于 `payload_crypto_middleware` 位于 `jwt` 之前，登录、注册与业务请求均享受统一解密保护。
  - **零 `deps/csilk` 改动方案**：
    - **响应加密**：直接复用 `csilk` 现有 `csilk_get_response_body()` + `csilk_set_response_body_ex()`（无需修改 21 个控制器及 `common/response.h`）。
    - **Query 解密**：直接复用 `csilk` 现有 `csilk_parse_query(c, decrypted_qs)`（无需修改控制器 `csilk_get_query()`）。
    - **请求体解密**：`payload_crypto_middleware` 将解密后的请求明文缓冲区与原始 `Content-Type` 挂载到 `csilk_set_ex(c, "mf_enc_ctx", enc_ctx, mf_enc_ctx_free)`；新增薄适配层 `backend/src/common/request_body.{h,c}`：
      - `mf_bind_json(c)`：有解密明文时直接调用 `csilk_json_parse(enc_ctx->req_plain_body)`，否则回退 `csilk_bind_json(c)`（机械替换全仓 30 个文件约 93 处调用）。
      - `mf_get_body(c, &len)`：有解密明文时返回 `(req_plain_body, req_plain_len)`，否则回退 `csilk_get_body(c, &len)`（仅 `services/import_service.c` 1 处调用）。
      - `mf_multipart_parse(c, cb)`：密文上传时按 `X-Enc-Orig-Type` 中的 `boundary=` 解析 `req_plain_body` 并回调 `csilk_multipart_part_t`，明文时直接委托 `csilk_multipart_parse(c, cb)`（仅 `file_controller.c`、`receipt_controller.c`、`ai_mcp_controller.c` 3 处调用）。
    - **防回归静态守卫**：在 `scripts/` 中新增检查脚本，禁止业务代码直接调用裸 `csilk_bind_json(` / `csilk_get_body(` / `csilk_multipart_parse(`（仅允许 `common/request_body.*` 与 `payload_crypto_middleware.c`）。
  - **性能指标**：服务端单次 `RSA-2048` 私钥解包 `≤ 1.5ms`，`100KB AES-256-GCM` 加解密 `≤ 0.2ms`（OpenSSL AES-NI），单请求上下文内存增量 `≤ 256B`（仅挂载元数据时；解密缓冲随请求生命周期释放，结束时 `OPENSSL_cleanse` 擦除 `DEK` 与明文）。

---

## 3. 加密传输协议与报文规范

### 3.1 统一线缆格式（Header 携带密钥信封）

为使 `GET` / `DELETE` / `POST` / `PUT` / `PATCH` 及二进制上传下载共用同一密钥传递机制，每请求的包裹密钥统一置于 HTTP Header，业务体和 Query 参数各自独立使用 `AES-256-GCM` 加密。

| Header / 字段 | 方向 | 必填 | 格式与约束 |
|---|---|---|---|
| `X-Enc-Version` | 请求 / 响应 | 是（加密时） | 固定字符串 `"1"`；未携带时按 `MINEFOLIO_API_ENCRYPTION` 策略判定 |
| `X-Enc-Kid` | 请求 | 是 | 当前公钥指纹，SHA-256(SPKI DER) 前 8 字节十六进制（16 chars，如 `"a1b2c3d4e5f60708"`） |
| `X-Enc-Key` | 请求 | 是 | `Base64URL(RSA-OAEP-SHA256(pubKey, DEK_32B))`（342 chars） |
| `X-Enc-Ts` | 请求 | 是 | 客户端发送时的 Unix 秒级时间戳（允许服务端时间窗 `±60s`） |
| `X-Enc-Nonce` | 请求 | 是 | `Base64URL(16B 随机字节)`，60s 内同一 `(kid, nonce)` **MUST NOT** 重复 |
| `X-Enc-Query` | 请求 | 仅含 Query 时 | `Base64URL(iv_12B \|\| ciphertext \|\| tag_16B)`；原 URL **MUST NOT** 保留明文查询参数 |
| `X-Enc-Orig-Type` | 请求 / 响应 | 仅二进制流时 | 密文为二进制流（`application/vnd.minefolio.enc-bin`）时还原原始 `Content-Type` |

### 3.2 严格 AAD 域分离规范（MUST）

所有 `AES-256-GCM` 操作 **MUST** 绑定关联认证数据（`AAD`），防止密文被跨接口平移、请求/响应互换或 SSE 帧乱序攻击：

| 加密对象 | AAD 构造模板（UTF-8 字节串） | 说明 |
|---|---|---|
| **请求体（Body）** | `v1\|req\|<METHOD>\|<PATH>\|<ts>\|<nonce>\|<kid>` | 例：`v1\|req\|POST\|/api/transactions\|1733368800\|...\|a1b2...` |
| **查询参数（Query）** | `v1\|qry\|<METHOD>\|<PATH>\|<ts>\|<nonce>\|<kid>` | 明文为标准 URL Query 串（如 `asset_id=12&page=1`） |
| **响应体（Response）** | `v1\|res\|<METHOD>\|<PATH>\|<ts>\|<nonce>` | 绑定请求级 `ts` 与 `nonce`，确保响应与当次请求强绑定 |
| **SSE 事件帧** | `v1\|sse\|<METHOD>\|<PATH>\|<ts>\|<nonce>\|<seq>` | `seq` 从 `1` 单调递增，防丢帧、重放与乱序注入 |

> **IV 生成约束（MUST）**：同一 `DEK` 下每条记录（Query、Req Body、Resp Body、每条 SSE 帧）**MUST** 使用 CSPRNG 生成独立 `12` 字节 `iv`（或以不同 `4B` 域前缀 + `8B` 单调计数器保证 `(DEK, iv)` 全局永不重复）。

### 3.3 请求、响应与二进制载荷格式

#### 1. JSON 请求/响应加密信封（`Content-Type: application/vnd.minefolio.enc+json`）

```json
// Request Body (POST /api/transactions)
{
  "iv": "k3f9x2a8m1p0q7w4",     // String | 必填 | Base64URL 编码的 12 字节随机 IV（无 '=' 填充）
  "ct": "9fA2bC...7xZ1"         // String | 必填 | Base64URL(AES-256-GCM 密文 || 16 字节 AuthTag)
}

// Response Body (HTTP 200, X-Enc-Version: 1)
{
  "iv": "r8n4v1c6z2b9y5t0",     // String | 必填 | Base64URL 编码的 12 字节随机响应 IV
  "ct": "3mK9pL...2wQ8"         // String | 必填 | 解密后还原为 {"code":0,"message":"ok","data":{...}}
}
```

#### 2. 敏感 GET Query 加密流程

- **前端（`http.ts`）**：拦截 `config.params` 与 `url` 中 `?` 后的查询串，序列化为标准 `URLSearchParams` 字符串；生成 `X-Enc-Query` 密文头后，从最终发送 URL 中移除全部明文查询参数（仅保留路径如 `/api/transactions`）。
- **后端（`payload_crypto_middleware.c`）**：校验并通过 `AAD(v1|qry|...)` 解密 `X-Enc-Query` 后，调用 `csilk_parse_query(c, decrypted_query)` 写入上下文 `query_params` 哈希表，控制器 `csilk_get_query()` / `parse_page_params()` 无需任何修改。

#### 3. 二进制上传下载格式（`Content-Type: application/vnd.minefolio.enc-bin`）

针对票据 OCR `multipart/form-data` 上传与 CSV / SQLite 备份 `blob` 下载（`nginx` 上限 `25MB`），为避免 Base64 带来的 `33%` 体积膨胀，采用紧凑二进制信封：

```text
+---------------+----------+------------+------------------------+-----------------+
| Magic (4B)    | Ver (1B) | IV (12B)   | Ciphertext (N Bytes)   | AuthTag (16B)   |
| "MFEC"        | 0x01     | CSPRNG IV  | AES-256-GCM(DEK, raw)  | GCM 16B Tag     |
+---------------+----------+------------+------------------------+-----------------+
```

- 上传时原 `Content-Type`（含 `multipart/form-data; boundary=...`）置于 `X-Enc-Orig-Type`；后端解密后还原 `Content-Type` 与请求体供 `file_parser.h` / `csilk` 解析。
- 下载时若客户端发起请求已启用加密且响应体为二进制流，中间件加密后设置 `Content-Type: application/vnd.minefolio.enc-bin` 与 `X-Enc-Orig-Type`，前端 `http.ts` 解密后重建 `new Blob([plainBytes], { type: origType })` 返回业务层。

---

## 4. API 契约与异常边界设计

### 4.1 核心接口契约

#### 1. 公钥与加密能力协商接口（扩展现有端点）

| 要素 | 值 |
|---|---|
| Method | `GET` |
| Path | `/api/auth/public-key` |
| Auth | 公开白名单（JWT 豁免） |
| Idempotency | 幂等（可短时缓存；客户端收到 `1010` 时强制刷新） |

- **限流策略**：复用现有认证/匿名 IP 限流（单 IP `120 req/min`，突发 `200 req`），防恶意刷取。
- **数据安全**：仅暴露 RSA 公钥（SPKI/JWK）与当前服务策略元信息，**MUST NOT** 暴露任何私钥或环境变量细节。

```json
// Response 200
{
  "code": 0,                              // Number | 必填 | 0 表示成功
  "message": "ok",                        // String | 必填 | 状态描述
  "data": {
    "public_key": {                       // Object | 必填 | 兼容现有 JWK 结构
      "kty": "RSA",                       // String | 必填 | 固定 "RSA"
      "n": "xjlCRBqk...",                 // String | 必填 | Base64URL 模数 (2048-bit)
      "e": "AQAB"                         // String | 必填 | Base64URL 公钥指数
    },
    "kid": "a1b2c3d4e5f60708",            // String | 必填 | 当前激活公钥指纹 (16-hex)
    "enc_version": 1,                     // Number | 必填 | 支持的加密信封协议版本
    "enc_mode": "optional",               // String | 必填 | 枚举: off, optional, required
    "alg": "RSA-OAEP-256+A256GCM",        // String | 必填 | 协商算法套件标识
    "server_time": 1733368800             // Number | 必填 | 服务端 Unix 秒级时间戳（供前端校准时钟偏移）
  }
}
```

#### 2. 加密路由覆盖矩阵与白名单

| 路由 / 类型 | 加密模式 (`optional` / `required`) | 说明 |
|---|---|---|
| `/api/*` 常规 JSON 接口 | 按全局开关（默认全覆盖） | 请求 + Query + 响应全量加密 |
| `/api/ai/chat`, `/api/ai/workflows/run` | 全量帧级加密 | 请求加密 + SSE 响应每帧加密 |
| `/api/files/*`, `/api/receipts/*`, `/api/export/*`, `/api/admin/backup` | 二进制信封 `MFEC` | `≤ 25MB` 整包对称加密 |
| `/healthz`, `/api/auth/public-key`, `OPTIONS *` | **MUST 豁免** | 探活、公钥协商、CORS 预检 |
| `/api/auth/oauth/*`（浏览器回调重定向） | **MUST 豁免** | 第三方 OAuth 重定向回调无法携带自定义加密头 |
| `/mcp` | **MUST 豁免**（仅走 TLS） | 外部 MCP JSON-RPC 客户端不具备私有加密信封能力 |

### 4.2 请求全链路时序与异常分支

客户端在发送加密请求前先校验本地缓存公钥，服务端在中间件完成私钥解包、防重放与密文认证，并在异常分支中明确区分可自动恢复错误与不可重试错误。

```mermaid
sequenceDiagram
    participant Client as Frontend (http.ts)
    participant Nginx as Nginx (TLS 1.3)
    participant CryptoMW as payload_crypto_middleware
    participant KeyMgr as key_manager + NonceCache
    participant Handler as JWT + Domain Controller

    Client->>Client: 1. Ensure cached JWK + kid (or GET /api/auth/public-key)
    Client->>Client: 2. Gen DEK(32B), Nonce(16B), ts + AES-GCM Query/Body + RSA-OAEP(DEK)
    Client->>Nginx: Request + X-Enc-Version/Kid/Key/Ts/Nonce (+ X-Enc-Query)
    Nginx->>CryptoMW: Proxy request over loopback

    alt enc_mode == off or Exempt Route
        CryptoMW->>Handler: Pass through plaintext
        Handler-->>Client: Plaintext response
    else enc_mode == required and missing X-Enc-Version
        CryptoMW-->>Client: HTTP 200 {"code":1012,"message":"ENCRYPTION_REQUIRED"}
        Note over Client: Refresh public-key & retry encrypted
    else Header present: verify kid, ts, nonce & decrypt
        CryptoMW->>KeyMgr: Lookup private key by kid (active or previous 300s)
        alt kid unknown or expired
            KeyMgr-->>CryptoMW: KEY_EXPIRED
            CryptoMW-->>Client: HTTP 200 {"code":1010,"message":"KEY_EXPIRED"}
            Note over Client: clearCryptoKeyCache(), refetch key & retry once
        else ts skew > 60s or Nonce replayed
            KeyMgr-->>CryptoMW: REPLAY_OR_CLOCK_SKEW
            CryptoMW-->>Client: HTTP 200 {"code":1011,"message":"REPLAY_OR_CLOCK_SKEW"}
            Note over Client: Sync server_time offset & retry once with new nonce
        else RSA decrypt / AES-GCM tag failed
            CryptoMW-->>Client: HTTP 200 {"code":1013,"message":"DECRYPT_FAILED"}
            Note over Client: Do NOT retry, surface error & count IP penalty
        else Decrypt & AAD verified
            CryptoMW->>CryptoMW: Store DEK in ctx, parse query & set decrypted body
            CryptoMW->>Handler: csilk_next(c)
            Handler-->>CryptoMW: Response body in ctx
            CryptoMW->>CryptoMW: AES-GCM encrypt response with DEK + AAD(v1|res|...) & cleanse DEK
            CryptoMW-->>Client: HTTP 200 + X-Enc-Version: 1 + {"iv","ct"}
            Client->>Client: Decrypt with in-memory DEK & unwrapEnvelope()
        end
    end
```

### 4.3 AI SSE 流式响应逐帧加密协议（总-图-分）

Minefolio 的 AI 对话与工作流均收敛在 [backend/src/common/sse.c](file:///home/quintin/Data/source/c_cpp/Minefolio/backend/src/common/sse.c) 与 [frontend/src/api/ai.ts](file:///home/quintin/Data/source/c_cpp/Minefolio/frontend/src/api/ai.ts)。加密模式下不更改业务逻辑，仅由 `mf_sse_send()` 感知上下文 `DEK` 并将 `event` 与 `data` 合并加密后以单行 `data:` 帧输出。

```mermaid
sequenceDiagram
    participant AIFront as Frontend (ai.ts readSseJsonEvents)
    participant CryptoMW as payload_crypto_middleware
    participant AICtrl as AI Controller / Runtime
    participant SSE as common/sse.c (mf_sse_send)

    AIFront->>CryptoMW: POST /api/ai/chat (X-Enc-* + encrypted prompt)
    CryptoMW->>CryptoMW: Decrypt request & store DEK + seq=0 in ctx
    CryptoMW->>AICtrl: csilk_next(c)
    AICtrl->>SSE: mf_sse_init(c)
    SSE-->>AIFront: HTTP 200 text/event-stream + X-Enc-Version: 1

    loop Each LLM chunk / tool event (seq = 1, 2, ...)
        AICtrl->>SSE: mf_sse_send(c, event, json_data)
        SSE->>SSE: Increment seq & pack {"event":event,"data":json_data}
        SSE->>SSE: AES-GCM(DEK, iv, plain, AAD="v1|sse|POST|/api/ai/chat|ts|nonce|seq")
        SSE-->>AIFront: event: enc / data: {"seq":N,"iv":"...","ct":"..."}
        alt seq == expectedSeq and GCM Tag valid
            AIFront->>AIFront: Decrypt frame & dispatch inner {event, data}
        else seq mismatch or GCM Tag invalid
            AIFront->>AIFront: Abort stream immediately & raise integrity error
        end
    end

    AICtrl->>SSE: mf_sse_end(c)
    Note over CryptoMW: csilk_ctx_defer cleanses DEK when stream closes
```

- **帧结构设计**：外层固定为 `event: enc\ndata: {"seq":1,"iv":"...","ct":"..."}\n\n`，真实事件类型（`delta`、`tool_call`、`action_draft`、`done`）被包在密文 JSON `{"event":"...","data":{...}}` 内，同步隐藏事件类型侧信道；心跳注释 `: keepalive\n\n` 保持原样不消耗 `seq`。
- **流结束清理**：通过 `csilk_ctx_defer(c, mf_enc_ctx_free, enc_ctx)` 绑定上下文清理回调，确保正常结束、客户端断开或 `csilk_panic` 异常退出时均释放内存并用 `OPENSSL_cleanse()` 擦除 `DEK`。

### 4.4 全局加密错误码、限流与重试策略

| Code | 标识 | 触发条件 | 服务端行为 | 客户端重试策略 |
|:----:|---|---|---|---|
| `1010` | `KEY_EXPIRED` | `X-Enc-Kid` 不在当前/宽限密钥槽 | 直接拒绝（不执行 RSA 运算） | 调用 `clearCryptoKeyCache()` 重新拉取公钥并**静默重试 1 次** |
| `1011` | `REPLAY_OR_CLOCK_SKEW` | `\|now - X-Enc-Ts\| > 60s` 或 `nonce` 已存在 | 拒绝请求 | 依据 `/api/auth/public-key` 的 `server_time` 校准偏移后**重试 1 次** |
| `1012` | `ENCRYPTION_REQUIRED` | `enc_mode == required` 但缺少 `X-Enc-Version` | 拒绝明文访问 | 强制拉取公钥并升级为加密请求后**重试 1 次** |
| `1013` | `DECRYPT_FAILED` | RSA 解包失败、Base64URL 非法或 GCM AuthTag 校验失败 | 记入审计日志并计入 IP 解密失败惩罚计数 | **立刻报错，禁止重试** |
| `429` | `RATE_LIMITED` | 解密失败惩罚阈值或常规限流触发 | 返回 `429` + `Retry-After` Header | 按 `Retry-After` **指数退避重试** (`1s → 2s → 4s`) |

**防 RSA CPU DoS 限流策略（MUST）**：
- 常规业务接口沿用全局限流，并对解密失败（`1013`）增加独立令牌桶惩罚：单 IP 连续解密失败 **10 次/分钟** 触发 `429` 冷却 `60s`，避免攻击者通过伪造 `X-Enc-Key` 耗尽服务端 `RSA-2048` 私钥计算核。

---

## 5. 密钥生命周期、降级兼容与运维细节

### 5.1 密钥持久化与双槽平滑轮换

当前 `backend/src/config/key_manager.c` 仅在内存中生成单一无标识密钥对，重启即失效且无法轮换。升级方案如下：
1. **双槽密钥管理**：`key_manager` 维护 `active` 与 `previous` 两个 RSA-2048 密钥槽，各自带有 `16-hex` `kid`（SPKI DER SHA-256 截断）与 `expires_at`。
2. **轮换与宽限期**：支持环境变量 `MINEFOLIO_RSA_KEY_PATH`（挂载持久化 PEM，重启不丢）或定时自动轮换（默认每 `24h` 轮换一次），旧私钥进入 `previous` 槽保留 `300s` 宽限期，确保正在进行的请求与流式响应无缝平滑过渡。
3. **线程安全**：`key_manager` 读取采用读写锁（`pthread_rwlock_t`）或原子指针交换 + 引用计数，避免多 Worker 并发读写竞争。

### 5.2 纯 HTTP 内网环境降级策略

在家庭 NAS / 内网 IP（`http://192.168.x.x:8080`）场景，浏览器禁用 `window.crypto.subtle`：
1. **RSA-OAEP**：直接复用现有 [frontend/src/utils/rsa-oaep.ts](file:///home/quintin/Data/source/c_cpp/Minefolio/frontend/src/utils/rsa-oaep.ts)（基于 `crypto.getRandomValues` + `BigInt` 模幂）。
2. **AES-256-GCM**：在 `crypto.ts` 中封装统一适配器 `getAesGcmProvider()`：
   - 若 `globalThis.crypto?.subtle` 存在 → 直接调用硬件加速原生 API。
   - 若不存在 → 懒加载 `import('./aes-gcm')` 使用零外部依赖的纯 TS NIST SP 800-38D 实现 `aesGcmEncryptPure / aesGcmDecryptPure`；随机数仍由 `crypto.getRandomValues` 提供。
3. **安全性提示**：非 HTTPS 下应用层加密可防止代理服务器/抓包工具明文查看报文，但仍无法防范针对页面静态 JS 的主动篡改，应在设置页与文档中明确提示用户公网环境务必开启 HTTPS。

### 5.3 CORS 与中间件细节（零 `csilk` 改动）

- [cors_middleware.c](file:///home/quintin/Data/source/c_cpp/Minefolio/backend/src/middlewares/cors_middleware.c) 的 `allow_headers` **MUST** 补充：`X-Enc-Version,X-Enc-Kid,X-Enc-Key,X-Enc-Ts,X-Enc-Nonce,X-Enc-Query,X-Enc-Orig-Type`。
- 在不改动 `csilk` 结构体 `csilk_cors_config_t` 的前提下，`cors_middleware_wrapper` 与 `cors_preflight_handler` **MUST** 在调用 `csilk_cors_middleware()` 前/后直接通过 `csilk_set_header(c, "Access-Control-Expose-Headers", "X-Enc-Version,X-Enc-Orig-Type")` 暴露加密响应头，确保 Capacitor WebView 与跨域浏览器能够读取响应加密标记并触发解密。

---

## 6. 分阶段落地路线与验收门禁

为确保每次提交可独立编译、测试与回滚，建议分 4 个阶段实施：

| 阶段 | 核心交付物 | 验收与测试门禁 |
|---|---|---|
| **Phase 1：后端密钥、中间件与请求适配层** | 新增 `common/request_body.{h,c}`（`mf_bind_json` / `mf_get_body` / `mf_multipart_parse`）并完成全仓调用替换与静态守卫（零 `deps/csilk` 改动）；升级 `key_manager.{h,c}`（`kid` + 双槽轮换 + `enc_mode`）；新增 `payload_crypto_middleware.{h,c}` 与 `Nonce` 防重放表；接入 `main.c` 与 `cors_middleware.c` | `./backend/tests/run_isolated.sh build/unit/integration` 全通过；ASan 零泄漏；C 单元测试覆盖正常加解密、`1010/1011/1012/1013`、AAD 篡改与 `Nonce` 重放拒绝 |
| **Phase 2：前端 Axios 全量加解密与降级** | 新增纯 TS 懒加载 [aes-gcm.ts](file:///home/quintin/Data/source/c_cpp/Minefolio/frontend/src/utils/aes-gcm.ts)；扩展 `crypto.ts`（AES-256-GCM + 公钥版本缓存）；新增 `payload-crypto.ts` 并改造 `http.ts` 拦截器（请求/Query/响应加解密与 `1010/1011/1012` 自动刷新重试） | `npm --prefix frontend run check && npm --prefix frontend run test:isolated` 全通过；Vitest 覆盖 `crypto.subtle` 与无 `subtle` 纯 JS 降级双路径；`build` 与 `build:mobile` 通过 |
| **Phase 3：AI SSE 流式帧加密与二进制信封** | 改造 `backend/src/common/sse.c` 逐帧加密与 `seq` 绑定；改造 `frontend/src/api/ai.ts` `readSseJsonEvents` 逐帧解密校验；支持 `MFEC` 二进制上传/下载信封 | AI 对话/工作流流式回归测试通过；乱序/篡改 `seq` 触发流中止；票据上传与 CSV/SQLite 备份导出验证通过 |
| **Phase 4：TLS 1.3 基线与端到端合规验证** | 更新 [nginx/minefolio.conf](file:///home/quintin/Data/source/c_cpp/Minefolio/nginx/minefolio.conf) 提供 HTTPS / TLS 1.3 + HSTS 模板；更新 Android `network_security_config.xml` 禁明文；新增 Playwright 全栈抓包断言（验证 Network 载荷无明文 JSON） | `./scripts/verify.sh --all` 全量通过；E2E 验证 `optional` 与 `required` 两种模式下登录、记账、交易、AI 对话、导出全链路正常 |

---

## 7. 上游 `csilk` 框架 Issue 草案（后续演进）

待后续 `csilk` 上游排期支持后，可提交如下最小增强 Issue；合并后 Minefolio 仅需把 `payload_crypto_middleware` 切换为原生 Hook，`mf_bind_json` / `mf_get_body` / `mf_multipart_parse` 即可退化为直通或移除，**前端协议与线缆格式保持 100% 不变**：

```markdown
Title: feat(ctx,cors): support middleware request-body replacement and Access-Control-Expose-Headers

### Summary
`csilk` currently provides `csilk_get_response_body()` + `csilk_set_response_body_ex()` for
response-transforming middleware (compression, encryption), but lacks the symmetric request-side
setter and CORS `Expose-Headers` configuration. Adding them avoids application-level wrapper
shims around `csilk_bind_json`, `csilk_get_body`, and `csilk_multipart_parse`.

### Proposed API
1. `void csilk_set_request_body_ex(csilk_ctx_t* c, const char* body, size_t len, csilk_ownership_t ownership);`
   - Symmetric with `csilk_set_response_body_ex()`.
   - Releases any existing request body per ownership, assigns `(body, len, ownership)`, and
     ensures subsequent `csilk_get_body*()`, `csilk_bind_json*()`, `csilk_parse_form_urlencoded()`,
     and `csilk_multipart_parse()` read the replaced buffer.
2. `const char* expose_headers;` on `csilk_cors_config_t`
   - Emits `Access-Control-Expose-Headers: <expose_headers>` when non-NULL/non-empty in
     `csilk_cors_middleware()`.
```

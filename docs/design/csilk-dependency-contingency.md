# Minefolio 对 csilk 的依赖清单与升级/替换预案

**状态**：设计预案（供维护者执行，已同步至 `csilk v2.0.3` 基线）
**日期**：2026-12-14
**适用范围**：`backend/CMakeLists.txt` 及所有引用 `csilk_*` 的后端源码

> 背景：csilk 是作者自研框架，Minefolio 的 HTTP、数据库、JSON、加密与 AI 调用都构建在它之上。本文件列出实际使用面，给出低风险的版本升级路径与分层替换预案，降低单点依赖风险。相关决策见 `docs/adr/ADR-001-c23-csilk.md`。

---

## 0. 版本锁定机制

- 默认版本：定义在 `backend/CMakeLists.txt` 的缓存变量：
  - `MINEFOLIO_CSILK_GIT_TAG`：`v2.0.3`
  - `MINEFOLIO_CSILK_AI_GIT_TAG`：`v2.1.1`
  - `MINEFOLIO_CMOD_GIT_TAG`：`v0.1.0`
- 本地优先：可通过 `-DMINEFOLIO_CSILK_SOURCE_DIR=...`（以及对应的 `AI`/`CMOD` 变量）指定本地 checkout；若 `deps/csilk/CMakeLists.txt` 存在也会优先使用，不触发网络更新（升级后注意勿残留旧版 `deps/csilk`）。
- 已知构建开关：`CSILK_ENABLE_OPENAPI` 固定为 `OFF`（绕过 CMake 3.31 下 `csilk_openapi` 同时加入 `WHOLE_ARCHIVE` 与 `LINK_GROUP:RESCAN` 的链接冲突；Minefolio 通过 `docs/openapi/openapi.json` 独立维护规范）。
- 升级演练：
  ```bash
  cmake -S backend -B backend/build-next -G "Unix Makefiles" \
    -DMINEFOLIO_CSILK_GIT_TAG=v2.0.3
  ./backend/tests/run_isolated.sh build backend/build-next
  ./backend/tests/run_isolated.sh unit backend/build-next
  ```
- 替换演练：把 `MINEFOLIO_CSILK_SOURCE_DIR` 或 `deps/csilk` 指向候选实现或 fork，无需改动 CMakeLists。

---

## 1. API 使用面清单（按源码调用点统计）

统计口径：`backend/src/**/*.{c,h}` 与 `backend/tools/*.c` 中 `csilk_*` 符号的出现次数（含类型名）。

| 类别 | 不同符号数 | 调用点（含类型） | 代表符号 | 集中位置 |
| :--- | ---: | ---: | :--- | :--- |
| JSON（yyjson 封装） | 50 | ~15,329 | `csilk_json_t`、`csilk_json_free`、`csilk_json_get_string`、`csilk_json_add_string` | 全局 DTO/Controller/Repository |
| DB pool / 参数化查询 / 事务 / 迁移 | 26 | ~2,338 | `csilk_db_pool_t`、`csilk_db_query_param_json`、`csilk_db_exec_param`、`csilk_db_pool_free` | `infrastructure/database/`、`infrastructure/repositories/` |
| ctx / 请求参数 / 响应 | 26 | ~1,141 | `csilk_ctx_t`、`csilk_ctx_get_param`、`csilk_ctx_get_query`、`csilk_json_error`、`csilk_abort` | `interfaces/http/controllers/`、`common/response` |
| app / 路由 / 中间件 | 21 | ~393 | `csilk_app_get_ext`、`csilk_app_post_ext`、`csilk_app_t`、`csilk_app_post` | `src/main.c`、各 `*_controller.c` |
| AI chat / tools / session（`csilk-ai` + `cmod`） | 18 | ~169 | `csilk_ai_tool_t`、`csilk_ai_message_t`、`csilk_ai_t`、`csilk_ai_chat_response_free` | `services/ai/model/`、`services/ai/runtime/` |
| 加密 / JWT / RSA | 5 | ~13 | `csilk_rsa_decrypt`、`csilk_jwt_generate`、`csilk_jwt_verify_options` | `common/jwt`、`common/crypto`、`application/auth`、`middlewares/jwt_middleware` |

> 注：CSV、bcrypt 与 TOTP 已于升级至 `v2.0.3` 时本地化为 `backend/src/common/mf_{csv,bcrypt,totp}.{c,h}`，不再依赖 `csilk`。
| metrics / admin / logger | 若干 | ~10 | `csilk_metrics_middleware`、`csilk_admin_serve_secure`、`CSILK_LOG_*` | `src/main.c` |

**含直接 `#include <csilk/...>` 的文件很少**（5 个 `csilk/csilk.h`、3 个 `csilk/drivers/db.h`、1 个 `csilk/crypto/bcrypt.h`），绝大多数通过 umbrella header 引入。这意味着**接口收敛是可行的**：优先在少数边界文件中替换 include，再逐层收敛调用点。

---

## 2. 升级路径（低风险优先）

1. **锁定基线**：在当前版本跑完整验证矩阵（见 §4），保存结果。
2. **版本演练**：用 `MINEFOLIO_CSILK_GIT_TAG` 构建新版本，只跑 CTest；有 API 破坏则优先适配编译错误。
3. **双引擎集成**：跑 SQLite 与 PostgreSQL 两套集成测试，重点观察迁移与参数化查询行为。
4. **Sanitizer**：跑 ASan + UBSan 单元测试，确认无新增内存/未定义行为问题。
5. **灰度**：先在 `--workers 1` 环境验证，再验证多线程 worker 下的缓存/共享状态（尤其 token_version 缓存与 MCP 并发）。
6. **更新基线**：通过后在 CHANGELOG 记录版本变化，更新 README 技术栈表。

---

## 3. 分层替换预案

若需要完全脱离 csilk，按**依赖倒序**逐层替换，每一层都有独立的回归边界：

| 阶段 | 替换对象 | 候选方案 | 隔离方式 | 验证 |
| :--- | :--- | :--- | :--- | :--- |
| 1 | JSON | yyjson 直接调用并封装兼容层 | 新增 `common/json_compat.h`，保持 `csilk_json_*` 命名桥接 | 单元 DTO 测试 |
| 2 | 加密 / JWT / bcrypt | OpenSSL + 自实现 JWT 或 libsodium | 已集中在 `common/jwt`、`auth` | 2FA / OAuth / 密码回归测试 |
| 3 | 数据库 | 直接使用 sqlite3 + libpq | 已集中在 `infrastructure/database/` 与 Repository | 双引擎集成 + 迁移测试 |
| 4 | 路由 / 中间件 / SSE | libuv / 自建路由 或 切换成熟 C 框架 | Controller 薄层只依赖 ctx 抽象 | 全量集成测试 |
| 5 | AI chat 封装 | 直接调用 LLM HTTP API | 集中在 `services/ai/model/` | AI 工作流与 trace 测试 |

**原则**：先隔离「数据表示」（JSON/DB/加密），再替换「控制流」（HTTP server）。前者是纯函数式边界，风险最低；后者涉及线程模型与生命周期，放在最后。

---

## 4. 回归验证清单

每次升级或替换后至少执行：

```bash
# 1. 单元测试（100 项）
cmake -S backend -B backend/build -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build backend/build --parallel 4
ctest --test-dir backend/build --output-on-failure -j4

# 2. SQLite 集成测试（CI 中 20 个脚本）
bash scripts/test.sh fast

# 3. PostgreSQL 集成测试（需 PG 16 服务，设置 MINEFOLIO_DB_DRIVER=postgres）

# 4. ASan + UBSan
cmake -S backend -B backend/build-asan -DMINEFOLIO_SANITIZE=ON
ctest --test-dir backend/build-asan --output-on-failure -j2

# 5. 覆盖率门禁（整体 + core 双门禁）
bash scripts/check_db_contract.sh
bash scripts/check_migration_versions.sh

# 6. 微基准（确认无数量级性能回退）
./scripts/benchmark.sh
```

需特别关注的语义点：

- `csilk_db_query_param_json` 的 `?` 在 PostgreSQL 下转 `$N` 的绑定顺序；
- 迁移引擎的 CRLF 规范化哈希与 Baseline 行为；
- worker 线程下 `token_version` 缓存与 MCP 并发调用（见 ADR-003）；
- `cmod` / `csilk-ai` 在真实上游超时、SSE 流式中断与取消传播下的行为边界（`test_ai_loop_hardening.sh` 当前按 `< 45s` 收敛上限验证）。

---

## 5. 触发器

出现以下任一情况时启动升级/替换预案：

- csilk 连续 6 个月无维护且 issue 无法得到响应；
- 出现无法在工作层绕过的内存安全或安全问题；
- 需要 Minefolio 支持 MSVC / Windows 原生构建；
- 新版本 API 破坏导致维护成本超过替换成本。

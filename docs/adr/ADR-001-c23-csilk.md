# ADR-001：后端采用 C23 + csilk 框架

- **状态**：已接受
- **日期**：2026-11-30
- **适用范围**：`backend/CMakeLists.txt`、`backend/src/main.c`、`backend/src/interfaces/http/`、`backend/src/infrastructure/database/`

## 上下文

Minefolio 是个人自托管财务系统，部署形态包括 Docker、NAS 与移动端后端。选型时需要在以下约束间取舍：

- 资源占用要低（常驻内存、镜像体积、启动时间）；
- 金融计算要可预测（无 GC 停顿、无隐藏的运行时调度）；
- 需要 HTTP/2、SSE 流式输出、数据库双引擎、JWT/JWT 版本吊销、迁移引擎等能力；
- 单人维护，不能把大量时间花在自建 HTTP 服务器与协议细节上。

## 决策

1. 使用 **C23**（GCC 14 / Clang 18）作为后端语言，编译期强检查（`-Wall -Wextra -Wpedantic`）。
2. 使用作者自研的 **csilk（当前锁定 v2.0.3，搭配 csilk-ai v2.1.1 / cmod v0.1.0）** 作为 HTTP/DB/JSON/加密基础设施，通过 CMake `FetchContent` 引入；`MINEFOLIO_CSILK_SOURCE_DIR` 或 `deps/csilk` 本地 checkout 存在时优先使用本地版本。
3. csilk 版本通过 `MINEFOLIO_CSILK_GIT_TAG` CMake 缓存变量锁定，可显式覆盖做升级演练。
4. 业务代码与 csilk 的访问集中在少数边界：Controller（HTTP）、Repository（DB）、`common/response`（JSON 响应）、Middleware（鉴权/限流）；领域层与金融核心不直接依赖 csilk。

## 后果

**正面**

- 二进制与常驻内存可控，适合长期常驻的小主机部署；
- csilk 内置迁移引擎、JWT、bcrypt、SSE、MCP 客户端等能力，避免重复造轮子；
- CMake 默认开启 clang-format 门禁与 ASan/UBSan 可选构建，编译期质量门槛高。

**负面 / 风险**

- 单点依赖：csilk 由同一作者维护，若停止维护需自行分叉或替换；
- 定点数核心（`core/financial/decimal*`）已通过双后端抽象提供纯 ISO C 2×64 位便携回退（兼容 MSVC 与 32 位目标），但后端整体仍依赖 csilk 及 POSIX/C23 生态，目前服务端构建限于 GCC/Clang；
- 框架 API 使用面广（JSON 约 1.1 万处、DB 约 1900 处调用点），整体替换成本高。

## 替代方案

- **C++ + Boost.Beast / drogon**：生态更成熟，但引入 ABI/异常/构建复杂度，且不符合「极简运行时」目标。
- **Go / Rust**：内存安全与并发模型更好，但运行时/GC 或语言学习成本与现有 C 代码资产不兼容。
- **纯 C + libuv + 自建路由**：可控性最高，但需要自行实现 HTTP/2、SSE、迁移等，维护成本不可接受。

## 缓解措施

依赖升级/替换的分层预案、API 使用面清单与回归验证清单见 `docs/design/csilk-dependency-contingency.md`。

## 参考

- `backend/CMakeLists.txt:16-31`（FetchContent 与可覆盖的版本变量）
- `deps/csilk/src/core/server/server_lifecycle.c:647`（worker 线程模型）
- `docs/benchmarks/BENCHMARK_REPORT.md`

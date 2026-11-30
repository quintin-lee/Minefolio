# ADR-005：移动端离线优先（Capacitor + sql.js WASM）

- **状态**：已接受
- **日期**：2026-11-30
- **适用范围**：`frontend/src/{db,sync,views-mobile}/`、`frontend/src/api/`、`frontend/src/utils/http.ts`

## 上下文

移动端使用场景包括网络不稳定（通勤、旅行）与完全离线。目标是：核心记账/查看功能离线可用，联网后与服务端同步；同时保持桌面端与移动端共享 API 层与 TypeScript 类型。

## 决策

1. 使用 Capacitor 6 打包 Android/iOS，Web 视图内运行 Vue 3 移动端页面。
2. 本地数据库使用 **sql.js（SQLite 编译为 WASM）**，以 base64 嵌入产物（`frontend/src/db/generated/sql-wasm-base64.ts`），避免外部资源依赖；数据库文件通过 WebCrypto 非导出密钥加密后持久化。
3. 桌面端与移动端共享 `src/api/` 与 `src/types/`；移动端通过 `src/utils/server-url.ts` 支持运行时配置服务端地址与延迟探测。
4. `SyncEngine.ts` 负责增量拉取/推送，按 `ledger_id` 隔离作用域，并有 epoch guard 与冲突处理；网络错误由 `http.ts` 的移动端模式抑制全局 401 跳转与重复 Toast。
5. 离线库与同步表按 `ledger_id` 隔离，与服务端多账本空间模型一致。

## 后果

**正面**

- 离线可记账、可查看，联网后自动同步；
- 服务端地址可配置，便于自托管用户指向自己的实例；
- 类型与 API 层复用，双端行为一致。

**负面**

- WASM 以 base64 内联，前端包体增大（生成文件约 8800 行）；
- 同步引擎逻辑复杂（约 820 行），冲突与 epoch 边界是缺陷高发区；
- 移动端测试需要覆盖离线/弱网/冲突场景，CI 中仅运行 mobile Playwright 项目。

## 替代方案

- **纯在线 PWA + 缓存**：实现简单，但离线写入能力缺失。
- **原生 SQLite 插件**：性能更好，但需要维护原生模块，跨端一致性下降。
- **IndexedDB 自研存储**：无 SQL 语义，难以复用服务端数据模型。

## 参考

- `frontend/src/db/`、`frontend/src/sync/SyncEngine.ts`
- `frontend/src/utils/http.ts`、`frontend/src/utils/server-url.ts`
- `frontend/vite.config.mobile.ts`

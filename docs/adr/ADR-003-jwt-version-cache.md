# ADR-003：JWT token_version 缓存与吊销语义

- **状态**：已接受
- **日期**：2026-11-30
- **适用范围**：`backend/src/middlewares/jwt_middleware.c`、`backend/src/common/token_version_cache.{h,c}`、`backend/src/application/auth/`

## 上下文

JWT 是无状态的，但「登出 / 改密码 / 管理员禁用用户」需要让已签发的 token 立即失效。项目采用 `users.token_version` 版本号方案：token 载荷携带 `v`，鉴权时与数据库中的版本比对。

鉴权是热路径，每次请求都查 `users` 单行会带来数据库压力；但完全缓存又会延长吊销生效时间。csilk 是**单进程 worker 线程**模型（`csilk_spawn_workers()` 创建线程而非进程），因此进程内静态缓存天然被所有 worker 共享。

## 决策

1. 保留进程内 token_version 缓存，但抽取为独立模块 `common/token_version_cache.{h,c}`，API 为 `tv_cache_try_get/put/invalidate/reset`。
2. 缓存命中条件：未过期 **且** `found==true` **且** 版本号相同；`found=false`（用户被禁用/不存在）永不命中。
3. TTL 由 **5s 缩短为 2s**：API 触发的吊销通过 `tv_cache_invalidate()` 立即清空该用户缓存，对所有 worker 线程生效（进程内广播）；2s 只约束**外源**修改（另一实例、CLI、手工 SQL）的滞后窗口。
4. 缓存淘汰保持 ring 策略：优先复用同用户槽位 → 过期/空槽 → 单调时间哈希槽；被淘汰用户下次回源，绝不会拿到错误答案。
5. 缓存模块不触碰数据库；DB 查询仍由 `jwt_middleware.c` 负责，保持依赖方向清晰。

## 后果

**正面**

- API 吊销即时生效且跨所有 worker 线程；
- 外源版本变更的滞后从 5s 降到 2s；
- 缓存逻辑独立可测（命中/过期/失效/ring 淘汰/并发竞态均有单元测试）。

**负面 / 残留风险**

- 多实例部署时，一个实例的 API 吊销不会通知其他实例；其他实例最多在 2s 后通过 DB 查询感知版本变化。若要求跨实例即时吊销，需要引入共享失效通道（见被否方案）。
- 缓存命中时仍依赖时钟单调递增（`CLOCK_MONOTONIC`），宿主机挂起恢复后的时间计算由内核保证。

## 替代方案

- **每请求查库**：即时全局生效，但鉴权热路径每请求多一次单行查询；在 2s TTL 下收益有限，未采用。
- **跨实例纪元表 / Redis Pub/Sub**：可实现真正的跨实例广播，但引入共享状态与运维复杂度，超出当前自托管场景需求。
- **纯无状态 JWT + 短过期时间**：吊销依赖 token 自然过期，无法满足「立即踢出」要求。

## 参考

- `backend/src/common/token_version_cache.c`
- `backend/tests/unit/test_token_version_cache.c`
- `backend/src/middlewares/jwt_middleware.c:57-130`

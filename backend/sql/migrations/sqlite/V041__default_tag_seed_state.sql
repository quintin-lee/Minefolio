-- V041: 默认标签播种状态（按用户追踪，幂等懒种子）
-- 不做 backfill：已有用户由登录 / 访问标签接口时的懒种子补种默认标签。
CREATE TABLE IF NOT EXISTS tag_seed_state (
    user_id    INTEGER PRIMARY KEY REFERENCES users(id) ON DELETE CASCADE,
    seeded_at  TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);

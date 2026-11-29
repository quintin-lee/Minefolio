-- V042: 默认标签种子版本化（v1 -> v2 增量补种）
-- 已有行默认 seed_version=1，表示仅种入过 v1 的 8 个标签；
-- 下次懒种子会只补种 v2 新增标签，不重建用户已删除/改名的 v1 标签。
ALTER TABLE tag_seed_state ADD COLUMN seed_version INTEGER NOT NULL DEFAULT 1;

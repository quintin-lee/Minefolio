-- V054: AI 消息记忆溯源持久化与记忆关联实体过时检测 (PostgreSQL)

ALTER TABLE ai_messages ADD COLUMN IF NOT EXISTS memory_refs TEXT NOT NULL DEFAULT '';

ALTER TABLE ai_user_memories ADD COLUMN IF NOT EXISTS linked_entity_type TEXT NOT NULL DEFAULT '';
ALTER TABLE ai_user_memories ADD COLUMN IF NOT EXISTS linked_entity_id BIGINT NOT NULL DEFAULT 0;
ALTER TABLE ai_user_memories ADD COLUMN IF NOT EXISTS stale_reason TEXT NOT NULL DEFAULT '';

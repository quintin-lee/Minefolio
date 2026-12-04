-- V055: AI 长期记忆衰减归档原因与自动合并目标溯源 (PostgreSQL)

ALTER TABLE ai_user_memories ADD COLUMN IF NOT EXISTS archive_reason TEXT NOT NULL DEFAULT '';
ALTER TABLE ai_user_memories ADD COLUMN IF NOT EXISTS merged_into_id BIGINT NOT NULL DEFAULT 0;

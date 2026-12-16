-- V067: IM 待确认记账草案多平台与双通道状态扩展 (SQLite)

ALTER TABLE im_pending_actions ADD COLUMN platform TEXT NOT NULL DEFAULT 'wechat';
ALTER TABLE im_pending_actions ADD COLUMN im_user_id TEXT NOT NULL DEFAULT '';
ALTER TABLE im_pending_actions ADD COLUMN ledger_id INTEGER NOT NULL DEFAULT 0;
ALTER TABLE im_pending_actions ADD COLUMN source TEXT NOT NULL DEFAULT 'chat';
ALTER TABLE im_pending_actions ADD COLUMN status TEXT NOT NULL DEFAULT 'pending';
ALTER TABLE im_pending_actions ADD COLUMN summary_json TEXT NOT NULL DEFAULT '{}';

UPDATE im_pending_actions
   SET status = 'confirmed'
 WHERE consumed_at IS NOT NULL AND status = 'pending';

CREATE INDEX IF NOT EXISTS idx_im_pending_actions_user_status
    ON im_pending_actions(user_id, status, expires_at);

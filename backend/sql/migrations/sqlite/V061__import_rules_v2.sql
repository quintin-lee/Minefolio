-- V061: Import rules v2 - add tag binding, amount range matching, transfer detection

ALTER TABLE import_rules ADD COLUMN tag_ids TEXT DEFAULT '';
ALTER TABLE import_rules ADD COLUMN mark_transfer INTEGER DEFAULT 0;
ALTER TABLE import_rules ADD COLUMN amount_min TEXT DEFAULT '';
ALTER TABLE import_rules ADD COLUMN amount_max TEXT DEFAULT '';
ALTER TABLE import_rules ADD COLUMN rule_group TEXT DEFAULT '';

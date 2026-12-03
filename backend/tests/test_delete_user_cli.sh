#!/usr/bin/env bash
set -euo pipefail

# Resolve paths from the script location so the suite works both from the repo
# root and from backend/ (CI runs integration scripts with cwd=backend).
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
BUILD_DIR="${MINEFOLIO_BUILD_DIR:-$REPO_ROOT/backend/build}"
case "$BUILD_DIR" in
  /*) ;;
  *) BUILD_DIR="$REPO_ROOT/backend/$BUILD_DIR" ;;
esac
BIN="${1:-$BUILD_DIR/delete-user}"
SQL_DIR="${2:-$REPO_ROOT/backend/sql}"
TMP_DIR="$(mktemp -d /tmp/mf_del_user_test.XXXXXX)"
trap 'rm -rf "$TMP_DIR"' EXIT

DB="$TMP_DIR/test.db"
BKP_DIR="$TMP_DIR/backups"
mkdir -p "$BKP_DIR"

[ -x "$BIN" ] || { echo "FAIL: binary not executable: $BIN" >&2; exit 1; }
sqlite3 "$DB" < "$SQL_DIR/migration.sql"
sqlite3 "$DB" < "$SQL_DIR/migrations/sqlite/V036__deduplicate_categories_and_unique_index.sql"

# Seed: admin, alice, bob, carol, ai_settings, shared ledger + non-owner ref
sqlite3 "$DB" <<'SQL'
INSERT INTO ai_settings (id, config_json) VALUES (1, '{"anchor":1}');
INSERT INTO users (id, username, password, role, disabled) VALUES
  (1, 'root_admin', 'x', 'admin', 0),
  (2, 'alice', 'x', 'user', 0),
  (3, 'bob', 'x', 'user', 0),
  (4, 'carol', 'x', 'user', 0);

INSERT INTO ledgers (id, owner_id, name, is_default) VALUES
  (10, 2, 'AlicePriv', 1),
  (11, 2, 'SharedAB', 0),
  (12, 3, 'BobPriv', 1),
  (13, 4, 'CarolLedger', 1);

INSERT INTO ledger_members (ledger_id, user_id, role) VALUES
  (10, 2, 'owner'),
  (11, 2, 'owner'),
  (11, 3, 'editor'),
  (12, 3, 'owner'),
  (13, 4, 'owner'),
  (13, 2, 'editor');

INSERT INTO categories (id, user_id, name, type, asset_type, ledger_id) VALUES
  (100, 2, 'Cash', 'asset', 'cash', 11),
  (101, 2, 'MemberCat', 'expense', 'cash', 13);

INSERT INTO accounts (id, user_id, ledger_id, name, institution) VALUES
  (200, 2, 11, 'Card', 'bank_card'),
  (201, 3, 11, 'Card', 'bank_card'),
  (202, 2, 13, 'AliceInCarol', 'other');

INSERT INTO assets (id, user_id, category_id, name, account_id, ledger_id) VALUES
  (300, 2, 100, 'AliceCash', 200, 11),
  (301, 3, 100, 'BobCash', 201, 11);

INSERT INTO daily_expenses (id, user_id, category_id, asset_id, expense_type, amount, expense_date, ledger_id) VALUES
  (400, 4, 101, 300, 'expense', 15, '2026-11-10', 13);

INSERT INTO savings_goals (id, user_id, name, target_amount) VALUES (1, 2, 'GoalA', 1000);
INSERT INTO im_bot_instances (id, mf_user_id, platform, adapter) VALUES (1, 2, 'wechat', 'ilink');
INSERT INTO im_push_outbox (id, instance_id, mf_user_id, title, content, expires_at_ts) VALUES (1, 1, 2, 't', 'c', 9999999999);
INSERT INTO im_pending_actions (code, user_id, session_id, draft_token, args_json, expires_at) VALUES ('abc', 2, 1, 'tok', '{}', 9999999999);
SQL

# 1. list --json
LIST_JSON="$("$BIN" list --driver sqlite --dsn "$DB" --json)"
printf '%s' "$LIST_JSON" | python3 -c "import sys,json; d=json.load(sys.stdin); assert len(d['users'])==4"

# 2. inspect alice --json (read-only)
INSPECT_JSON="$("$BIN" inspect alice --driver sqlite --dsn "$DB" --json)"
printf '%s' "$INSPECT_JSON" | python3 -c "
import sys, json
d = json.load(sys.stdin)
assert d['user']['username'] == 'alice'
assert d['is_last_active_admin'] is False
assert d['total_related_rows'] >= 8
assert len(d['shared_ledgers']) == 2
"

# 3. Non-interactive safety guards
set +e
echo "" | "$BIN" delete alice --driver sqlite --dsn "$DB" --no-backup >/dev/null 2>&1
RC_NO_YES=$?
echo "" | "$BIN" delete alice --driver sqlite --dsn "$DB" --yes --no-backup >/dev/null 2>&1
RC_NO_CONFIRM=$?
echo "" | "$BIN" delete alice --driver sqlite --dsn "$DB" --yes --confirm wrong --no-backup >/dev/null 2>&1
RC_WRONG_CONFIRM=$?
set -e
[ "$RC_NO_YES" -eq 71 ]
[ "$RC_NO_CONFIRM" -eq 71 ]
[ "$RC_WRONG_CONFIRM" -eq 2 ]
[ "$(sqlite3 "$DB" "SELECT COUNT(*) FROM users WHERE username='alice'")" -eq 1 ]

# 4. --dry-run does not mutate DB
DRY_JSON="$("$BIN" delete alice --driver sqlite --dsn "$DB" --dry-run --yes --confirm alice --json)"
printf '%s' "$DRY_JSON" | python3 -c "import sys,json; d=json.load(sys.stdin); assert d['dry_run'] is True and d['user']['username']=='alice'"
[ "$(sqlite3 "$DB" "SELECT COUNT(*) FROM users WHERE username='alice'")" -eq 1 ]

# 5. Unwritable backup dir fails with exit 1 BEFORE delete
set +e
"$BIN" delete alice --driver sqlite --dsn "$DB" --backup-dir "/dev/null/impossible" --yes --confirm alice >/dev/null 2>&1
RC_BAD_BKP=$?
set -e
[ "$RC_BAD_BKP" -eq 1 ]
[ "$(sqlite3 "$DB" "SELECT COUNT(*) FROM users WHERE username='alice'")" -eq 1 ]

# 6. Postgres hard backup gate (without --no-backup) fails with exit 1
set +e
"$BIN" delete alice --driver postgres --dsn "host=127.0.0.1 port=1 dbname=none" --yes --confirm alice >/dev/null 2>&1
RC_PG_GATE=$?
set -e
[ "$RC_PG_GATE" -eq 1 ]

# 7. Real deletion with shared-ledger transfer + member refs reassignment + SQLite auto backup
DEL_JSON="$("$BIN" delete alice --driver sqlite --dsn "$DB" --backup-dir "$BKP_DIR" --transfer-ledgers-to bob --reassign-member-refs --yes --confirm alice --json)"
printf '%s' "$DEL_JSON" | python3 -c "
import sys, json, os
d = json.load(sys.stdin)
assert d['deleted'] is True
assert d['dry_run'] is False
assert os.path.isfile(d['backup_file'])
"

BKP_FILE="$(ls "$BKP_DIR"/pre-delete-alice-*.db)"
[ "$(sqlite3 "$BKP_FILE" "PRAGMA integrity_check;")" = "ok" ]
[ "$(sqlite3 "$BKP_FILE" "SELECT COUNT(*) FROM users WHERE username='alice'")" -eq 1 ]
[ "$(sqlite3 "$DB" "SELECT COUNT(*) FROM users WHERE username='alice'")" -eq 0 ]
[ "$(sqlite3 "$DB" "SELECT COUNT(*) FROM ai_settings WHERE id=1")" -eq 1 ]
[ "$(sqlite3 "$DB" "SELECT owner_id FROM ledgers WHERE id=11")" -eq 3 ]
[ "$(sqlite3 "$DB" "SELECT COUNT(*) FROM savings_goals WHERE user_id=2")" -eq 0 ]
[ "$(sqlite3 "$DB" "SELECT COUNT(*) FROM im_push_outbox WHERE mf_user_id=2")" -eq 0 ]
[ "$(sqlite3 "$DB" "SELECT COUNT(*) FROM im_pending_actions WHERE user_id=2")" -eq 0 ]
[ "$(sqlite3 "$DB" "SELECT user_id FROM categories WHERE id=101")" -eq 4 ]

# 8. Last active admin guard + --force-last-admin
set +e
"$BIN" delete root_admin --driver sqlite --dsn "$DB" --no-backup --yes --confirm root_admin >/dev/null 2>&1
RC_LAST_ADM=$?
set -e
[ "$RC_LAST_ADM" -eq 1 ]
"$BIN" delete root_admin --driver sqlite --dsn "$DB" --no-backup --force-last-admin --yes --confirm root_admin >/dev/null
[ "$(sqlite3 "$DB" "SELECT COUNT(*) FROM users WHERE username='root_admin'")" -eq 0 ]

echo "ALL test_delete_user_cli checks passed!"

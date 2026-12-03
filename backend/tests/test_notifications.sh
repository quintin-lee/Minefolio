#!/usr/bin/env bash
# Integration test for Notification Center REST API, producers, and user/ledger isolation.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
source "$SCRIPT_DIR/db_helper.sh"

db_init_context 8184 "notifications_e2e"
BASE="http://127.0.0.1:${PORT}/api"
TMP_DIR=$(mktemp -d)
DB_PATH="$DB_FILE"
export MINEFOLIO_JWT_SECRET="notifications_e2e_secret_32_bytes_min"
export TEST_JWT_SECRET="$MINEFOLIO_JWT_SECRET"

cleanup() {
    local rc=$?
    db_stop_server
    if [ "$rc" -ne 0 ] && [ -f "${TMP_DIR}/server.log" ]; then
        tail -n 40 "${TMP_DIR}/server.log" || true
    fi
    db_clean
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT

echo "== [Notifications E2E Test] Starting server on port $PORT =="
db_clean
db_start_server "$PORT" "${MINEFOLIO_BUILD_DIR:-$SCRIPT_DIR/../build}" "${TMP_DIR}/server.log"

rsa_encrypt() {
  local plain="$1"
  node -e "
const http = require('http');
http.get('$BASE/auth/public-key', (res) => {
  let d = '';
  res.on('data', c => d += c);
  res.on('end', async () => {
    const outer = JSON.parse(d);
    const jwk = typeof outer.data.public_key === 'string'
      ? JSON.parse(outer.data.public_key) : outer.data.public_key;
    const key = await crypto.subtle.importKey('jwk', jwk,
      {name:'RSA-OAEP', hash:'SHA-256'}, false, ['encrypt']);
    const enc = await crypto.subtle.encrypt({name:'RSA-OAEP'}, key, Buffer.from('$plain'));
    const arr = new Uint8Array(enc);
    process.stdout.write(btoa(String.fromCharCode(...arr))
      .replace(/\+/g,'-').replace(/\//g,'_').replace(/=+$/,''));
  });
});"
}

# 1. 注册 Alice (setup) 和 Bob
PASS_A=$(rsa_encrypt "PasswordAlice123!")
SETUP_A=$(curl -s -X POST "$BASE/system/setup" -H 'Content-Type: application/json' \
  -d "{\"username\":\"alice\",\"password_enc\":\"$PASS_A\"}")
if [ "$(echo "$SETUP_A" | jq -r '.code')" != "0" ]; then
  echo "Setup Alice failed: $SETUP_A"
  exit 1
fi
TOKEN_A=$(echo "$SETUP_A" | jq -r '.data.token')
LEDGER_A1=$(curl -s "$BASE/ledgers" -H "Authorization: Bearer $TOKEN_A" | jq -r '.data.list[0].id')

PASS_B=$(rsa_encrypt "PasswordBob123!")
REG_B=$(curl -s -X POST "$BASE/auth/register" -H 'Content-Type: application/json' \
  -d "{\"username\":\"bob\",\"password_enc\":\"$PASS_B\"}")
if [ "$(echo "$REG_B" | jq -r '.code')" != "0" ]; then
  echo "Register Bob failed: $REG_B"
  exit 1
fi
TOKEN_B=$(echo "$REG_B" | jq -r '.data.token')
LEDGER_B1=$(curl -s "$BASE/ledgers" -H "Authorization: Bearer $TOKEN_B" | jq -r '.data.list[0].id')

# 2. Alice 邀请 Bob 加入账本 A1 + 修改角色 -> 自动为 Bob 产生 2 条 ledger 通知
ADD_RES=$(curl -s -X POST "$BASE/ledgers/$LEDGER_A1/members" \
  -H "Authorization: Bearer $TOKEN_A" -H 'Content-Type: application/json' \
  -d '{"username":"bob","role":"editor"}')
if [ "$(echo "$ADD_RES" | jq -r '.code')" != "0" ]; then
  echo "Add member failed: $ADD_RES"
  exit 1
fi
UID_B=$(sqlite3 "$DB_PATH" "SELECT id FROM users WHERE username='bob'")
UPD_RES=$(curl -s -X PUT "$BASE/ledgers/$LEDGER_A1/members/$UID_B" \
  -H "Authorization: Bearer $TOKEN_A" -H 'Content-Type: application/json' \
  -d '{"role":"viewer"}')
if [ "$(echo "$UPD_RES" | jq -r '.code')" != "0" ]; then
  echo "Update member failed: $UPD_RES"
  exit 1
fi

# 3. 即使 Bob 带上隐式 X-Ledger-Id: $LEDGER_B1，全站未读角标也必须统计到账本 A1 的 2 条消息
UNREAD_RESP=$(curl -s "$BASE/notifications/unread-count" \
  -H "Authorization: Bearer $TOKEN_B" -H "X-Ledger-Id: $LEDGER_B1")
UNREAD_CNT=$(echo "$UNREAD_RESP" | jq -r '.data.unread_count | floor')
if [ "$UNREAD_CNT" != "2" ]; then
  echo "FAIL: Expected Bob unread_count=2 across all ledgers, got $UNREAD_RESP"
  exit 1
fi

# 4. 查询列表与显式按 ledger_id 过滤
LIST_ALL=$(curl -s "$BASE/notifications?page=1&page_size=10" -H "Authorization: Bearer $TOKEN_B")
TOTAL_ALL=$(echo "$LIST_ALL" | jq -r '.data.total | floor')
NOTIF_1=$(echo "$LIST_ALL" | jq -r '.data.list[0].id')
NOTIF_2=$(echo "$LIST_ALL" | jq -r '.data.list[1].id')
if [ "$TOTAL_ALL" != "2" ] || [ -z "$NOTIF_1" ] || [ "$NOTIF_1" = "null" ]; then
  echo "FAIL: Expected 2 notifications for Bob, got $LIST_ALL"
  exit 1
fi

# 5. 跨用户权限隔离：Alice 不能标已读/删除 Bob 的消息，也不能显式筛选 Bob 的私有账本
ALICE_READ_BOB=$(curl -s -X POST "$BASE/notifications/$NOTIF_1/read" -H "Authorization: Bearer $TOKEN_A")
if [ "$(echo "$ALICE_READ_BOB" | jq -r '.code')" != "1003" ]; then
  echo "FAIL: Expected 1003 when Alice marks Bob notification read, got $ALICE_READ_BOB"
  exit 1
fi
ALICE_FILTER_BOB=$(curl -s "$BASE/notifications?ledger_id=$LEDGER_B1" -H "Authorization: Bearer $TOKEN_A")
if [ "$(echo "$ALICE_FILTER_BOB" | jq -r '.code')" != "1004" ]; then
  echo "FAIL: Expected 1004 when Alice filters Bob ledger, got $ALICE_FILTER_BOB"
  exit 1
fi

# 6. 单条标已读 -> 未读数降为 1
MARK_ONE=$(curl -s -X POST "$BASE/notifications/$NOTIF_1/read" -H "Authorization: Bearer $TOKEN_B")
if [ "$(echo "$MARK_ONE" | jq -r '.code')" != "0" ]; then
  echo "FAIL: Mark one read failed: $MARK_ONE"
  exit 1
fi
UNREAD_AFTER_ONE=$(curl -s "$BASE/notifications/unread-count" -H "Authorization: Bearer $TOKEN_B" | jq -r '.data.unread_count | floor')
if [ "$UNREAD_AFTER_ONE" != "1" ]; then
  echo "FAIL: Expected unread_count=1 after mark one, got $UNREAD_AFTER_ONE"
  exit 1
fi

# 7. 单条删除 NOTIF_2 -> 剩余 1 条未读为 0
DEL_TWO=$(curl -s -X DELETE "$BASE/notifications/$NOTIF_2" -H "Authorization: Bearer $TOKEN_B")
if [ "$(echo "$DEL_TWO" | jq -r '.code')" != "0" ] || [ "$(echo "$DEL_TWO" | jq -r '.data.deleted')" != "true" ]; then
  echo "FAIL: Delete notification failed: $DEL_TWO"
  exit 1
fi

# 8. 插入一条未读再全部标已读 + 清空已读
sqlite3 "$DB_PATH" "INSERT INTO notifications (user_id, ledger_id, category, severity, title, is_read) VALUES ($UID_B, 0, 'system', 'info', 'sys_msg', 0);"
READ_ALL=$(curl -s -X POST "$BASE/notifications/read-all" -H "Authorization: Bearer $TOKEN_B")
if [ "$(echo "$READ_ALL" | jq -r '.code')" != "0" ] || [ "$(echo "$READ_ALL" | jq -r '.data.updated | floor')" != "1" ]; then
  echo "FAIL: Mark all read failed: $READ_ALL"
  exit 1
fi

CLEAR_READ=$(curl -s -X DELETE "$BASE/notifications/read" -H "Authorization: Bearer $TOKEN_B")
if [ "$(echo "$CLEAR_READ" | jq -r '.code')" != "0" ] || [ "$(echo "$CLEAR_READ" | jq -r '.data.deleted | floor')" != "2" ]; then
  echo "FAIL: Clear read failed: $CLEAR_READ"
  exit 1
fi

FINAL_TOTAL=$(curl -s "$BASE/notifications" -H "Authorization: Bearer $TOKEN_B" | jq -r '.data.total | floor')
if [ "$FINAL_TOTAL" != "0" ]; then
  echo "FAIL: Expected 0 notifications remaining after clear read, got $FINAL_TOTAL"
  exit 1
fi

echo "=== ALL NOTIFICATION CENTER E2E TESTS PASSED ==="

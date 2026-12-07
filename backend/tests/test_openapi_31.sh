#!/usr/bin/env bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$SCRIPT_DIR/db_helper.sh"
BACKEND_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
ROOT_DIR="$(cd "$BACKEND_DIR/.." && pwd)"
cd "$BACKEND_DIR"

PORT="${PORT:-8098}"
db_init_context "$PORT" "test_openapi_31"
export TEST_JWT_SECRET="test_openapi_31_secret_1234567890123456"
export ENABLE_OPENAPI=1
export MINEFOLIO_OPENAPI_SPEC_FILE="$ROOT_DIR/docs/openapi/openapi.json"

cleanup() {
    db_stop_server
    db_clean
}
trap cleanup EXIT INT TERM

echo "=== 1. Starting Minefolio server on port $PORT ==="
db_clean
db_start_server "$PORT" "${MINEFOLIO_BUILD_DIR:-$BACKEND_DIR/build}"

BASE="http://127.0.0.1:$PORT"

echo "=== 2. GET /openapi.json returns canonical 3.1 JSON ==="
HEADERS=$(curl -s -i --max-time 10 "$BASE/openapi.json")
echo "$HEADERS" | head -n 1
echo "$HEADERS" | grep -qi '^Content-Type: application/json' || {
    echo "FAIL: expected application/json Content-Type" >&2
    echo "$HEADERS" >&2
    exit 1
}

BODY=$(curl -s --max-time 10 "$BASE/openapi.json")
VER=$(echo "$BODY" | jq -r '.openapi')
[ "$VER" = "3.1.0" ] || {
    echo "FAIL: expected openapi=3.1.0, got '$VER'" >&2
    exit 1
}
EXPECTED_PATHS=$(jq '.paths | length' "$MINEFOLIO_OPENAPI_SPEC_FILE")
ACTUAL_PATHS=$(echo "$BODY" | jq '.paths | length')
[ "$ACTUAL_PATHS" = "$EXPECTED_PATHS" ] || {
    echo "FAIL: path count $ACTUAL_PATHS != canonical $EXPECTED_PATHS" >&2
    exit 1
}
echo "  openapi=$VER paths=$ACTUAL_PATHS"

echo "=== 3. GET /healthz still works ==="
curl -sf --max-time 10 "$BASE/healthz" | grep -q '"status":"up"' || {
    echo "FAIL: /healthz changed" >&2
    exit 1
}

echo "PASS: test_openapi_31"

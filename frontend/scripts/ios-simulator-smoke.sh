#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FRONTEND_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

OUT_DIR_ARG="ios-smoke-artifacts"
BUNDLE_ID="com.minefolio.app"
WAIT_SECONDS=10

while [ "$#" -gt 0 ]; do
  case "$1" in
    --output-dir)
      OUT_DIR_ARG="$2"
      shift 2
      ;;
    --bundle-id)
      BUNDLE_ID="$2"
      shift 2
      ;;
    --wait-seconds)
      WAIT_SECONDS="$2"
      shift 2
      ;;
    -h|--help)
      cat <<'EOF'
Usage: ios-simulator-smoke.sh [--output-dir DIR] [--bundle-id ID] [--wait-seconds N]

Builds the Capacitor iOS app for an available iPhone Simulator, installs and launches it,
captures screenshot + unified logs, and checks for startup crashes or bootstrap failures.
EOF
      exit 0
      ;;
    *)
      echo "[ios-smoke] ERROR: unknown option: $1" >&2
      exit 2
      ;;
  esac
done

cd "$FRONTEND_DIR"

if [ ! -d "ios/App/App.xcworkspace" ]; then
  echo "[ios-smoke] ERROR: ios/App/App.xcworkspace not found. Run 'npx cap add ios && npx cap sync ios' first." >&2
  exit 1
fi

case "$OUT_DIR_ARG" in
  /*) OUT_DIR="$OUT_DIR_ARG" ;;
  *) OUT_DIR="$FRONTEND_DIR/$OUT_DIR_ARG" ;;
esac

mkdir -p "$OUT_DIR"
DERIVED_DATA="$(mktemp -d /tmp/mf-ios-sim-XXXXXX)"
UDID=""
DEVICE_NAME=""
BOOTED=0
CLEANUP_CAPTURED=0

capture_diagnostics() {
  if [ "$BOOTED" -eq 1 ] && [ -n "$UDID" ] && [ "$CLEANUP_CAPTURED" -eq 0 ]; then
    CLEANUP_CAPTURED=1
    if [ ! -s "$OUT_DIR/simulator-launch.png" ]; then
      xcrun simctl io "$UDID" screenshot "$OUT_DIR/simulator-launch.png" >/dev/null 2>&1 || true
    fi
    if [ ! -s "$OUT_DIR/simulator-app.log" ]; then
      xcrun simctl spawn "$UDID" log show --style compact --last 3m \
        --predicate 'process == "App" OR eventMessage CONTAINS[c] "minefolio" OR eventMessage CONTAINS[c] "capacitor"' \
        > "$OUT_DIR/simulator-app.log" 2>/dev/null || true
    fi
  fi
}

cleanup() {
  local exit_code=$?
  set +e
  if [ "$exit_code" -ne 0 ]; then
    capture_diagnostics
  fi
  if [ "$BOOTED" -eq 1 ] && [ -n "$UDID" ]; then
    xcrun simctl terminate "$UDID" "$BUNDLE_ID" >/dev/null 2>&1 || true
    xcrun simctl shutdown "$UDID" >/dev/null 2>&1 || true
  fi
  rm -rf "$DERIVED_DATA"
  exit "$exit_code"
}
trap cleanup EXIT

SELECTED_INFO="$(
  xcrun simctl list devices available -j | python3 -c '
import json
import re
import sys

data = json.load(sys.stdin)
devices_by_runtime = data.get("devices", {})

def parse_ios_version(runtime_id: str) -> tuple[int, ...] | None:
    m = re.search(r"SimRuntime\.iOS-([0-9-]+)$", runtime_id)
    if not m:
        return None
    return tuple(int(p) for p in m.group(1).split("-"))

candidates = []
for runtime_id, devs in devices_by_runtime.items():
    ver = parse_ios_version(runtime_id)
    if ver is None:
        continue
    for dev in devs:
        if not dev.get("isAvailable", False):
            continue
        name = str(dev.get("name", ""))
        udid = str(dev.get("udid", ""))
        if not name.startswith("iPhone") or not udid:
            continue
        is_non_se = 0 if "SE" in name else 1
        nums = tuple(int(n) for n in re.findall(r"\d+", name))
        candidates.append((ver, is_non_se, nums, name, udid))

if not candidates:
    sys.exit(1)

candidates.sort(reverse=True)
_, _, _, best_name, best_udid = candidates[0]
print(f"{best_udid}\t{best_name}")
'
)" || {
  echo "[ios-smoke] ERROR: no available iPhone simulator found" >&2
  exit 1
}

UDID="$(printf '%s' "$SELECTED_INFO" | cut -f1)"
DEVICE_NAME="$(printf '%s' "$SELECTED_INFO" | cut -f2-)"
echo "[ios-smoke] Selected Simulator: $DEVICE_NAME ($UDID)"

xcrun simctl boot "$UDID" >/dev/null 2>&1 || true
BOOTED=1
xcrun simctl bootstatus "$UDID" -b

echo "[ios-smoke] Building Debug Simulator app..."
xcodebuild \
  -workspace ios/App/App.xcworkspace \
  -scheme App \
  -configuration Debug \
  -destination "id=$UDID" \
  -derivedDataPath "$DERIVED_DATA" \
  CODE_SIGNING_ALLOWED=NO \
  build

APP_PATH="$DERIVED_DATA/Build/Products/Debug-iphonesimulator/App.app"
if [ ! -d "$APP_PATH" ]; then
  echo "[ios-smoke] ERROR: built App.app not found at $APP_PATH" >&2
  exit 1
fi

if [ ! -f "$APP_PATH/public/index.html" ]; then
  echo "[ios-smoke] ERROR: web assets missing in simulator bundle ($APP_PATH/public/index.html)" >&2
  exit 1
fi

python3 scripts/configure-ios-plist.py \
  --plist "$APP_PATH/Info.plist" \
  --package-json package.json \
  --verify

DIAG_DIR="$HOME/Library/Logs/DiagnosticReports"
PRE_CRASH_FILE="$(mktemp "$DERIVED_DATA/pre-crash.XXXXXX")"
if [ -d "$DIAG_DIR" ]; then
  find "$DIAG_DIR" -maxdepth 1 -type f \( -name 'App-*' -o -name 'Minefolio-*' \) -exec basename {} \; \
    | sort -u > "$PRE_CRASH_FILE"
fi

xcrun simctl uninstall "$UDID" "$BUNDLE_ID" >/dev/null 2>&1 || true
xcrun simctl install "$UDID" "$APP_PATH"

LAUNCH_OUT="$(xcrun simctl launch "$UDID" "$BUNDLE_ID")"
echo "[ios-smoke] Launch output: $LAUNCH_OUT"
APP_PID="$(printf '%s' "$LAUNCH_OUT" | awk '{print $NF}')"
if ! printf '%s' "$APP_PID" | grep -Eq '^[0-9]+$' || [ "$APP_PID" -le 0 ]; then
  echo "[ios-smoke] ERROR: failed to parse launched PID from: $LAUNCH_OUT" >&2
  exit 1
fi

echo "[ios-smoke] Waiting ${WAIT_SECONDS}s for WKWebView & WASM bootstrap..."
sleep "$WAIT_SECONDS"

xcrun simctl io "$UDID" screenshot "$OUT_DIR/simulator-launch.png"
if [ ! -s "$OUT_DIR/simulator-launch.png" ]; then
  echo "[ios-smoke] ERROR: screenshot is empty or missing at $OUT_DIR/simulator-launch.png" >&2
  exit 1
fi

xcrun simctl spawn "$UDID" log show --style compact --last 3m \
  --predicate 'process == "App" OR eventMessage CONTAINS[c] "minefolio" OR eventMessage CONTAINS[c] "capacitor"' \
  > "$OUT_DIR/simulator-app.log" || true
CLEANUP_CAPTURED=1

if ! kill -0 "$APP_PID" >/dev/null 2>&1; then
  echo "[ios-smoke] ERROR: app process PID $APP_PID is no longer running after ${WAIT_SECONDS}s" >&2
  tail -n 60 "$OUT_DIR/simulator-app.log" >&2 || true
  exit 1
fi

if [ -d "$DIAG_DIR" ]; then
  POST_CRASH_FILE="$(mktemp "$DERIVED_DATA/post-crash.XXXXXX")"
  find "$DIAG_DIR" -maxdepth 1 -type f \( -name 'App-*' -o -name 'Minefolio-*' \) -exec basename {} \; \
    | sort -u > "$POST_CRASH_FILE"
  NEW_CRASHES="$(comm -13 "$PRE_CRASH_FILE" "$POST_CRASH_FILE" || true)"
  if [ -n "$NEW_CRASHES" ]; then
    echo "[ios-smoke] ERROR: new crash report(s) detected:" >&2
    printf '%s\n' "$NEW_CRASHES" >&2
    while IFS= read -r report_name; do
      [ -n "$report_name" ] || continue
      cp "$DIAG_DIR/$report_name" "$OUT_DIR/" || true
      echo "--- $report_name (head -n 80) ---" >&2
      head -n 80 "$DIAG_DIR/$report_name" >&2 || true
    done <<< "$NEW_CRASHES"
    exit 1
  fi
fi

if grep -Fq '[minefolio-mobile] bootstrap failed' "$OUT_DIR/simulator-app.log"; then
  echo "[ios-smoke] ERROR: bootstrap failure detected in simulator logs:" >&2
  grep -n -C 5 'bootstrap failed' "$OUT_DIR/simulator-app.log" >&2 || true
  exit 1
fi

echo "[ios-smoke] PASS: device=\"$DEVICE_NAME\" udid=$UDID pid=$APP_PID screenshot=$OUT_DIR/simulator-launch.png log=$OUT_DIR/simulator-app.log"

#!/usr/bin/env bash
# scripts/deploy-e2e.sh — 拉取镜像部署本地服务并运行桌面 E2E
#
# 由 scripts/ci.sh 在 CI 结论为 success 后调用，也可手动运行。
# 部署策略：docker compose pull + up -d（保留数据卷）；仅在系统未初始化时创建管理员。
#
# 用法: ./scripts/deploy-e2e.sh [--help]

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
FRONTEND_DIR="$REPO_DIR/frontend"

BASE="${E2E_DESKTOP_URL:-http://127.0.0.1}"
TIMEOUT="${E2E_DEPLOY_TIMEOUT:-180}"
ADMIN_USER="${E2E_ADMIN_USER:-admin}"
ADMIN_PASS="${E2E_ADMIN_PASSWORD:-12345678}"
ALLOW_MOCK="${E2E_ALLOW_MOCK_LOGIN:-0}"

log()  { printf '[deploy-e2e] %s\n' "$*"; }
die()  { printf '[deploy-e2e] ERROR: %s\n' "$*" >&2; exit 3; }

usage() {
  cat <<'EOF'
用法: deploy-e2e.sh [选项]

流程: docker compose pull → up -d（保留卷）→ 等待 /api/system/status 健康
      → 未初始化时用 admin/12345678 执行 /api/system/setup
      → 运行桌面 Playwright (chromium-desktop)

选项:
  -h, --help          显示帮助

环境变量:
  E2E_DESKTOP_URL       部署后服务地址（默认 http://127.0.0.1）
  E2E_DEPLOY_TIMEOUT    健康检查超时秒数（默认 180）
  E2E_ADMIN_USER        首次初始化的管理员名（默认 admin）
  E2E_ADMIN_PASSWORD    管理员密码（默认 12345678，与 e2e/global-setup.ts 一致）
  E2E_ALLOW_MOCK_LOGIN  已初始化但凭据不符时，允许继续跑 E2E（global-setup 走 mock 兜底）
  MINEFOLIO_VERSION     compose 拉取的镜像 tag（由 .env 读取，默认 1.6.0）

退出码:
  0   E2E 通过
  1   E2E 失败（透传 playwright 退出码）
  3   预检/部署/初始化失败

注意: Playwright 的 global-setup 在 CI 环境变量存在时会跳过真实登录，
      因此本脚本显式 unset CI 后再运行 E2E。
EOF
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    -h|--help|help) usage; exit 0 ;;
    *) printf '[deploy-e2e] ERROR: 未知参数: %s（用 --help 查看）\n' "$1" >&2; exit 3 ;;
  esac
done

[[ "$TIMEOUT" =~ ^[0-9]+$ ]] || die "E2E_DEPLOY_TIMEOUT 必须是整数"
[ "$TIMEOUT" -gt 0 ] || die "E2E_DEPLOY_TIMEOUT 必须大于 0"

# ---------------------------------------------------------------- 预检
preflight() {
  local tool
  for tool in docker node npm curl jq; do
    command -v "$tool" >/dev/null 2>&1 || die "缺少 $tool，请先安装"
  done
  docker compose version >/dev/null 2>&1 || die "docker compose 插件不可用"
  [ -f "$REPO_DIR/.env" ] || die "缺少 $REPO_DIR/.env（compose 需要 MINEFOLIO_JWT_SECRET）"
  [ -x "$FRONTEND_DIR/node_modules/.bin/playwright" ] || \
    die "前端依赖未安装：请在 frontend/ 执行 npm ci && npx playwright install chromium"
}

# rsa_encrypt PLAINTEXT → base64url(RSA-OAEP(SHA-256) 密文)
# 密码通过环境变量传递，避免出现在进程参数里。
rsa_encrypt() {
  E2E_PLAIN="$1" node -e '
const http = require("http");
const { webcrypto } = require("crypto");
const url = new URL(process.argv[1]);
http.get(url, (res) => {
  let d = "";
  res.on("data", (c) => (d += c));
  res.on("end", async () => {
    try {
      const outer = JSON.parse(d);
      const raw = outer.data && outer.data.public_key;
      const jwk = typeof raw === "string" ? JSON.parse(raw) : raw;
      const key = await webcrypto.subtle.importKey(
        "jwk", jwk, { name: "RSA-OAEP", hash: "SHA-256" }, false, ["encrypt"]
      );
      const enc = await webcrypto.subtle.encrypt(
        { name: "RSA-OAEP" }, key, Buffer.from(process.env.E2E_PLAIN, "utf8")
      );
      process.stdout.write(Buffer.from(enc).toString("base64url"));
    } catch (e) {
      console.error("RSA 加密失败:", e.message);
      process.exit(1);
    }
  });
}).on("error", (e) => { console.error("获取公钥失败:", e.message); process.exit(1); });
' "$BASE/api/auth/public-key"
}

api_status() {
  curl -fsS "$BASE/api/system/status" 2>/dev/null || true
}

# ---------------------------------------------------------------- 部署
preflight

log "拉取镜像（tag 由 .env 的 MINEFOLIO_VERSION 决定）..."
(cd "$REPO_DIR" && docker compose pull) || die "docker compose pull 失败"

log "启动服务（保留数据卷）..."
(cd "$REPO_DIR" && docker compose up -d) || die "docker compose up -d 失败"

# ---------------------------------------------------------------- 健康检查
log "等待 $BASE 就绪（最多 ${TIMEOUT}s）..."
deadline=$(( $(date +%s) + TIMEOUT ))
STATUS_JSON=""
while :; do
  STATUS_JSON="$(api_status)"
  if [ -n "$STATUS_JSON" ] && printf '%s' "$STATUS_JSON" | jq -e '.code == 0' >/dev/null 2>&1; then
    break
  fi
  if [ "$(date +%s)" -ge "$deadline" ]; then
    log "健康检查超时，服务诊断信息："
    (cd "$REPO_DIR" && docker compose ps) || true
    (cd "$REPO_DIR" && docker compose logs --tail=50) || true
    die "服务未在 ${TIMEOUT}s 内就绪（$BASE/api/system/status）"
  fi
  sleep 2
done

# ---------------------------------------------------------------- 管理员初始化
initialized="$(printf '%s' "$STATUS_JSON" | jq -r '.data.initialized // ""')"
if [ "$initialized" = "false" ]; then
  log "系统未初始化，创建管理员 $ADMIN_USER ..."
  enc="$(rsa_encrypt "$ADMIN_PASS")" || die "密码加密失败"
  payload="$(jq -nc --arg u "$ADMIN_USER" --arg p "$enc" '{username:$u,password_enc:$p}')"
  res="$(curl -sS -X POST "$BASE/api/system/setup" -H 'Content-Type: application/json' -d "$payload")" || \
    die "初始化请求失败"
  code="$(printf '%s' "$res" | jq -r '.code // -1')"
  [ "$code" = "0" ] || die "初始化失败: $(printf '%s' "$res" | jq -r '.message // "未知错误"')"
  log "管理员已创建"
elif [ "$initialized" = "true" ]; then
  log "系统已初始化，校验 $ADMIN_USER 登录能力..."
  enc="$(rsa_encrypt "$ADMIN_PASS")" || die "密码加密失败"
  payload="$(jq -nc --arg u "$ADMIN_USER" --arg p "$enc" '{username:$u,password_enc:$p}')"
  res="$(curl -sS -X POST "$BASE/api/auth/login" -H 'Content-Type: application/json' -d "$payload")" || \
    die "登录校验请求失败"
  code="$(printf '%s' "$res" | jq -r '.code // -1')"
  if [ "$code" != "0" ]; then
    if [ "$ALLOW_MOCK" = "1" ]; then
      log "WARN: $ADMIN_USER 登录失败，继续运行（global-setup 将使用 mock storageState）"
    else
      die "$ADMIN_USER 登录失败；请设置正确的 E2E_ADMIN_PASSWORD，或设 E2E_ALLOW_MOCK_LOGIN=1 允许 mock 兜底"
    fi
  fi
else
  die "无法解析 /api/system/status 的 initialized 字段"
fi

# ---------------------------------------------------------------- 桌面 E2E
log "运行桌面 E2E（project=chromium-desktop, baseURL=$BASE）..."
(cd "$FRONTEND_DIR" && env -u CI E2E_DESKTOP_URL="$BASE" \
  npm run test:e2e -- --project=chromium-desktop --workers=1)
rc=$?
if [ "$rc" -eq 0 ]; then
  log "桌面 E2E 全部通过"
else
  log "桌面 E2E 失败（exit $rc）"
fi
exit "$rc"

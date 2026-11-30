#!/usr/bin/env bash
# scripts/delete-user.sh — 安全删除用户及相关数据（容器运维入口）
#
# 先执行全库一致性备份（scripts/backup.sh），再调用容器内 /app/delete-user
# 执行影响预览或单事务级联清理。
#
# 用法:
#   ./delete-user.sh list [--json]
#   ./delete-user.sh inspect (<username> | --id <user_id>) [--json]
#   ./delete-user.sh delete  (<username> | --id <user_id>) [选项]

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CONTAINER="${MINEFOLIO_CONTAINER:-minefolio}"

usage() {
  cat <<'EOF'
用法: delete-user.sh <subcommand> [选项]

子命令:
  list                                列出数据库用户
  inspect (<username> | --id <id>)    只读扫描关联表行数与共享账本冲突
  delete  (<username> | --id <id>)    安全备份后事务删除用户及关联数据
  help                                显示帮助

常用选项:
  --dry-run                           只做影响与冲突预览，不备份不删除
  --no-backup                         跳过脚本前置 scripts/backup.sh 备份
  --yes                               跳过交互确认（非交互模式需配 --confirm）
  --confirm <username>                显式确认待删用户名
  --transfer-ledgers-to <username>    将目标拥有的共享账本及账本内业务数据过户给指定用户
  --reassign-member-refs              将他人账本中被他人引用的成员实体过户给账本 owner
  --force-shared-ledgers              允许删除仅含空成员的 owned 共享账本
  --force-last-admin                  允许删除最后一个活跃管理员
  --id <user_id>                      按用户 ID 指定目标
  --json                              以 JSON 输出结果
  -h, --help                          显示帮助
EOF
}

log() { printf '[delete-user] %s\n' "$*" >&2; }
die() { printf '[delete-user] ERROR: %s\n' "$*" >&2; exit 1; }

[ "$#" -ge 1 ] || { usage; exit 1; }

# 提取可能位于最前面的全局标志（兼容 minefolio.sh --dry-run delete-user ...）
DRY_RUN=0
NO_BACKUP=0
BACKUP_DIR_GIVEN=0
EXPECT_BACKUP_DIR_VAL=0
SUBCMD=""
FORWARD_ARGS=()

for arg in "$@"; do
  if [ "$EXPECT_BACKUP_DIR_VAL" -eq 1 ]; then
    EXPECT_BACKUP_DIR_VAL=0
    FORWARD_ARGS+=("$arg")
    continue
  fi
  case "$arg" in
    -h|--help)
      if [ -z "$SUBCMD" ]; then
        usage
        exit 0
      fi
      FORWARD_ARGS+=("$arg")
      ;;
    --dry-run)
      DRY_RUN=1
      FORWARD_ARGS+=("$arg")
      ;;
    --no-backup)
      NO_BACKUP=1
      FORWARD_ARGS+=("$arg")
      ;;
    --backup-dir)
      BACKUP_DIR_GIVEN=1
      EXPECT_BACKUP_DIR_VAL=1
      FORWARD_ARGS+=("$arg")
      ;;
    --backup-dir=*)
      BACKUP_DIR_GIVEN=1
      FORWARD_ARGS+=("$arg")
      ;;
    list|inspect|delete|help)
      if [ -z "$SUBCMD" ]; then
        SUBCMD="$arg"
      else
        FORWARD_ARGS+=("$arg")
      fi
      ;;
    *)
      FORWARD_ARGS+=("$arg")
      ;;
  esac
done

[ -n "$SUBCMD" ] || { usage; exit 1; }
if [ "$SUBCMD" = "help" ]; then
  usage
  exit 0
fi

command -v docker >/dev/null 2>&1 || die "未找到 docker"
docker info >/dev/null 2>&1 || die "Docker daemon 不可达"
docker ps --format '{{.Names}}' | grep -qx "$CONTAINER" || die "容器 $CONTAINER 未运行"

EXEC_ARGS=("$SUBCMD")
if [ "${#FORWARD_ARGS[@]}" -gt 0 ]; then
  EXEC_ARGS+=("${FORWARD_ARGS[@]}")
fi
if [ "$SUBCMD" = "delete" ] && [ "$DRY_RUN" -eq 0 ] && [ "$NO_BACKUP" -eq 0 ] && [ "$BACKUP_DIR_GIVEN" -eq 0 ]; then
  log "执行删除前全量备份 (scripts/backup.sh)..."
  bash "$SCRIPT_DIR/backup.sh" >&2 || die "前置备份失败，已中止删除操作"
  EXEC_ARGS+=("--no-backup")
fi

DOCKER_TTY_ARGS=()
if [ -t 0 ] && [ -t 1 ]; then
  DOCKER_TTY_ARGS=(-it)
fi

exec docker exec ${DOCKER_TTY_ARGS[@]+"${DOCKER_TTY_ARGS[@]}"} "$CONTAINER" /app/delete-user "${EXEC_ARGS[@]}"

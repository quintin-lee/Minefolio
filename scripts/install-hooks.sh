#!/usr/bin/env bash
# scripts/install-hooks.sh — install a pre-commit shim that execs the tracked hook.
#
# This writes only into .git/hooks/; it does NOT change git config
# (core.hooksPath), so it is safe to run in a shared clone. Re-run after
# pulling hook changes — the shim always delegates to the tracked script.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
HOOKS_DIR="$ROOT_DIR/.git/hooks"
TRACKED_HOOK="$ROOT_DIR/.githooks/pre-commit"
TARGET="$HOOKS_DIR/pre-commit"

if [ ! -d "$HOOKS_DIR" ]; then
  printf '[hooks] ERROR: %s is not a git hooks directory\n' "$HOOKS_DIR" >&2
  exit 1
fi
if [ ! -x "$TRACKED_HOOK" ]; then
  printf '[hooks] ERROR: tracked hook missing or not executable: %s\n' "$TRACKED_HOOK" >&2
  exit 1
fi

if [ -e "$TARGET" ]; then
  if grep -qF "$TRACKED_HOOK" "$TARGET" 2>/dev/null; then
    printf '[hooks] shim already installed: %s\n' "$TARGET"
    exit 0
  fi
  BACKUP="$TARGET.bak.$(date +%s)"
  cp -p "$TARGET" "$BACKUP"
  printf '[hooks] existing hook backed up to %s\n' "$BACKUP"
fi

cat > "$TARGET" <<EOF
#!/usr/bin/env bash
# Shim installed by scripts/install-hooks.sh — delegates to the tracked hook.
exec "$TRACKED_HOOK" "\$@"
EOF
chmod +x "$TARGET"
printf '[hooks] installed %s -> %s\n' "$TARGET" "$TRACKED_HOOK"

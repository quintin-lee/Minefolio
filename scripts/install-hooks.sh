#!/usr/bin/env bash
# scripts/install-hooks.sh — install shims in .git/hooks/ that exec the tracked hooks.
#
# Installs pre-commit, post-merge, and post-checkout shims into .git/hooks/.
# This writes only into .git/hooks/; it does NOT change git config
# (core.hooksPath), so it is safe to run in a shared clone. Re-run after
# pulling hook changes — each shim always delegates to the tracked script.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
HOOKS_DIR="$ROOT_DIR/.git/hooks"

if [ ! -d "$HOOKS_DIR" ]; then
  printf '[hooks] ERROR: %s is not a git hooks directory\n' "$HOOKS_DIR" >&2
  exit 1
fi

HOOKS=(pre-commit post-merge post-checkout)

for hook in "${HOOKS[@]}"; do
  TRACKED_HOOK="$ROOT_DIR/.githooks/$hook"
  TARGET="$HOOKS_DIR/$hook"

  if [ ! -x "$TRACKED_HOOK" ]; then
    printf '[hooks] ERROR: tracked hook missing or not executable: %s\n' "$TRACKED_HOOK" >&2
    exit 1
  fi

  if [ -e "$TARGET" ] && grep -qF "$TRACKED_HOOK" "$TARGET" 2>/dev/null; then
    printf '[hooks] shim already installed: %s\n' "$TARGET"
    continue
  fi

  if [ -e "$TARGET" ]; then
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
done

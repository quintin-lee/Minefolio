#!/usr/bin/env bash
# Static check to prevent accidental usage of csilk_json_get_number() or csilk_json_get_int().
# DB driver paths may serialize column values as JSON string nodes, where those raw getters
# silently return 0.0 / 0! Code reading DB or untyped JSON MUST use db_get_num(), db_get_int(),
# db_get_decimal(), db_get_money(), or csilk_json_as_int64/double().

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
QUIET="${MINEFOLIO_QUIET:-0}"

while [ "$#" -gt 0 ]; do
  case "$1" in
    -q|--quiet)   QUIET=1; shift ;;
    -v|--verbose) QUIET=0; shift ;;
    -h|--help)
      echo "Usage: $(basename "$0") [-q|--quiet|-v|--verbose]"
      exit 0 ;;
    *)
      echo "[db-contract] ERROR: unknown argument: $1" >&2
      exit 2 ;;
  esac
done

MATCHES=$(grep -rnE "csilk_json_get_(number|int)\(" "$ROOT_DIR/backend/src" 2>/dev/null \
  | grep -v "^$ROOT_DIR/backend/src/common/db\.h:" || true)
if [ -n "$MATCHES" ]; then
  echo "❌ Forbidden call to csilk_json_get_number() / csilk_json_get_int() detected in backend/src:" >&2
  echo "$MATCHES" >&2
  echo "" >&2
  echo "Error: DB columns may be serialized as string nodes. Raw getters return 0.0/0 on string nodes." >&2
  echo "Please use db_get_num(), db_get_int(), db_get_decimal(), or csilk_json_as_int64() instead." >&2
  exit 1
fi

REPO_DIR="$ROOT_DIR/backend/src/infrastructure/repositories"
if [ -d "$REPO_DIR" ]; then
  FORBIDDEN_SQL_PATTERNS='strncat\(|strcat\(|SQL_APPEND|SQL_FMT'
  SQL_MATCHES=$(grep -rnE "$FORBIDDEN_SQL_PATTERNS" "$REPO_DIR" 2>/dev/null || true)
  if [ -n "$SQL_MATCHES" ]; then
    echo "❌ Forbidden legacy dynamic SQL assembly detected in repositories (use common/sql_builder.h):" >&2
    echo "$SQL_MATCHES" >&2
    exit 1
  fi
fi

WF_DIR="$ROOT_DIR/backend/src/services/ai/workflows"
if [ -d "$WF_DIR" ]; then
  WF_SQL_MATCHES=$(grep -rnE 'csilk_db_query_|csilk_db_exec_' "$WF_DIR" 2>/dev/null || true)
  if [ -n "$WF_SQL_MATCHES" ]; then
    echo "❌ Forbidden naked csilk_db_* SQL detected in AI workflows (use domain/ai/repository.h):" >&2
    echo "$WF_SQL_MATCHES" >&2
    exit 1
  fi
fi

TOOLS_DIR="$ROOT_DIR/backend/src/services/ai/tools"
if [ -d "$TOOLS_DIR" ]; then
  TOOLS_SQL_MATCHES=$(grep -rnE 'csilk_db_query_|csilk_db_exec_' "$TOOLS_DIR" 2>/dev/null || true)
  if [ -n "$TOOLS_SQL_MATCHES" ]; then
    echo "❌ Forbidden naked csilk_db_* SQL detected in AI tools (use domain/ai/repository.h):" >&2
    echo "$TOOLS_SQL_MATCHES" >&2
    exit 1
  fi
fi

# Prevent bypassing request_body.h decrypted payload wrapper in controllers and services
for dir in "$ROOT_DIR/backend/src/interfaces/http/controllers" "$ROOT_DIR/backend/src/services"; do
  if [ -d "$dir" ]; then
    RAW_BODY_MATCHES=$(grep -rnE 'csilk_bind_json\(|csilk_get_body\(|csilk_multipart_parse\(' "$dir" 2>/dev/null || true)
    if [ -n "$RAW_BODY_MATCHES" ]; then
      echo "❌ Forbidden raw csilk request-body call detected (use mf_bind_json / mf_get_body / mf_multipart_parse from common/request_body.h):" >&2
      echo "$RAW_BODY_MATCHES" >&2
      exit 1
    fi
  fi
done

# Enforce controller -> application layering (controllers must never include infrastructure repositories)
CTRL_DIR="$ROOT_DIR/backend/src/interfaces/http/controllers"
if [ -d "$CTRL_DIR" ]; then
  CTRL_REPO_MATCHES=$(grep -rnE '#include\s+"infrastructure/repositories/' "$CTRL_DIR" 2>/dev/null || true)
  if [ -n "$CTRL_REPO_MATCHES" ]; then
    echo "❌ Forbidden direct repository include in controller (route via application/* usecases):" >&2
    echo "$CTRL_REPO_MATCHES" >&2
    exit 1
  fi
fi

# Enforce ADR-006: ban mf_sql_bind_f64 in repositories
if [ -d "$REPO_DIR" ]; then
  F64_BIND_MATCHES=$(grep -rn 'mf_sql_bind_f64' "$REPO_DIR" 2>/dev/null || true)
  if [ -n "$F64_BIND_MATCHES" ]; then
    echo "❌ Forbidden mf_sql_bind_f64 call in repositories (ADR-006 requires string/decimal bindings):" >&2
    echo "$F64_BIND_MATCHES" >&2
    exit 1
  fi
fi

# Enforce modular monolith boundaries around services/ai/
AI_DIR="$ROOT_DIR/backend/src/services/ai"
if [ -d "$AI_DIR" ]; then
  AI_IFACE_MATCHES=$(grep -rnE '#include\s+"interfaces/' "$AI_DIR" 2>/dev/null || true)
  if [ -n "$AI_IFACE_MATCHES" ]; then
    echo "❌ Forbidden interface include inside services/ai/:" >&2
    echo "$AI_IFACE_MATCHES" >&2
    exit 1
  fi
fi

INFRA_DIR="$ROOT_DIR/backend/src/infrastructure"
if [ -d "$INFRA_DIR" ]; then
  INFRA_AI_MATCHES=$(grep -rnE '#include\s+"services/ai/' "$INFRA_DIR" 2>/dev/null || true)
  if [ -n "$INFRA_AI_MATCHES" ]; then
    echo "❌ Forbidden services/ai/ include inside infrastructure/:" >&2
    echo "$INFRA_AI_MATCHES" >&2
    exit 1
  fi
fi

CORE_DIR="$ROOT_DIR/backend/src/core"
if [ -d "$CORE_DIR" ]; then
  CORE_AI_MATCHES=$(grep -rnE '#include\s+"services/ai/' "$CORE_DIR" 2>/dev/null | grep -v "^$CORE_DIR/scheduler/" || true)
  if [ -n "$CORE_AI_MATCHES" ]; then
    echo "❌ Forbidden services/ai/ include inside core/ (outside scheduler/):" >&2
    echo "$CORE_AI_MATCHES" >&2
    exit 1
  fi
fi

if [ -d "$CTRL_DIR" ]; then
  CTRL_AI_MATCHES=$(grep -rnE '#include\s+"services/ai/' "$CTRL_DIR" 2>/dev/null \
    | grep -vE "^$CTRL_DIR/(ai_controller|ai_mcp_controller|ai_news_controller|holding_import_controller|im_bot_controller|mcp_server_controller)\.c:" \
    || true)
  if [ -n "$CTRL_AI_MATCHES" ]; then
    echo "❌ Forbidden services/ai/ include inside non-AI controller:" >&2
    echo "$CTRL_AI_MATCHES" >&2
    exit 1
  fi
fi

[ "$QUIET" -eq 0 ] && echo "✅ DB JSON stringification and unified SQL builder contract checks passed."
exit 0

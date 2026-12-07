#!/usr/bin/env bash
# Static check to prevent accidental usage of csilk_json_get_number() on DB results.
# csilk DB driver serializes ALL column values as JSON string nodes, where
# csilk_json_get_number() silently returns 0.0! Code querying database results MUST
# use db_get_num(), db_get_int(), db_get_decimal(), or db_get_money() from common/db.h.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

TARGET_DIRS=(
  "$ROOT_DIR/backend/src/infrastructure/repositories"
  "$ROOT_DIR/backend/src/services"
  "$ROOT_DIR/backend/src/core/ledger"
)

VIOLATIONS=0

for target in "${TARGET_DIRS[@]}"; do
  if [ -e "$target" ]; then
    MATCHES=$(grep -rn "csilk_json_get_number(" "$target" 2>/dev/null || true)
    if [ -n "$MATCHES" ]; then
      echo "❌ Forbidden call to csilk_json_get_number() detected in DB-result code:"
      echo "$MATCHES"
      VIOLATIONS=$((VIOLATIONS + 1))
    fi
  fi
done

if [ "$VIOLATIONS" -gt 0 ]; then
  echo ""
  echo "Error: DB columns are serialized as string nodes. csilk_json_get_number() returns 0.0 on string nodes."
  echo "Please use db_get_num(), db_get_int(), or db_get_decimal() from common/db.h instead."
  exit 1
fi

REPO_DIR="$ROOT_DIR/backend/src/infrastructure/repositories"
if [ -d "$REPO_DIR" ]; then
  FORBIDDEN_SQL_PATTERNS='strncat\(|strcat\(|SQL_APPEND|SQL_FMT'
  SQL_MATCHES=$(grep -rnE "$FORBIDDEN_SQL_PATTERNS" "$REPO_DIR" 2>/dev/null || true)
  if [ -n "$SQL_MATCHES" ]; then
    echo "❌ Forbidden legacy dynamic SQL assembly detected in repositories (use common/sql_builder.h):"
    echo "$SQL_MATCHES"
    exit 1
  fi
fi

WF_DIR="$ROOT_DIR/backend/src/services/ai/workflows"
if [ -d "$WF_DIR" ]; then
  WF_SQL_MATCHES=$(grep -rnE 'csilk_db_query_|csilk_db_exec_' "$WF_DIR" 2>/dev/null || true)
  if [ -n "$WF_SQL_MATCHES" ]; then
    echo "❌ Forbidden naked csilk_db_* SQL detected in AI workflows (use domain/ai/repository.h):"
    echo "$WF_SQL_MATCHES"
    exit 1
  fi
fi

TOOLS_DIR="$ROOT_DIR/backend/src/services/ai/tools"
if [ -d "$TOOLS_DIR" ]; then
  TOOLS_SQL_MATCHES=$(grep -rnE 'csilk_db_query_|csilk_db_exec_' "$TOOLS_DIR" 2>/dev/null || true)
  if [ -n "$TOOLS_SQL_MATCHES" ]; then
    echo "❌ Forbidden naked csilk_db_* SQL detected in AI tools (use domain/ai/repository.h):"
    echo "$TOOLS_SQL_MATCHES"
    exit 1
  fi
fi

# Prevent bypassing request_body.h decrypted payload wrapper in controllers and services
for dir in "$ROOT_DIR/backend/src/interfaces/http/controllers" "$ROOT_DIR/backend/src/services"; do
  if [ -d "$dir" ]; then
    RAW_BODY_MATCHES=$(grep -rnE 'csilk_bind_json\(|csilk_get_body\(|csilk_multipart_parse\(' "$dir" 2>/dev/null || true)
    if [ -n "$RAW_BODY_MATCHES" ]; then
      echo "❌ Forbidden raw csilk request-body call detected (use mf_bind_json / mf_get_body / mf_multipart_parse from common/request_body.h):"
      echo "$RAW_BODY_MATCHES"
      exit 1
    fi
  fi
done

# Enforce controller -> application layering (controllers must never include infrastructure repositories)
CTRL_DIR="$ROOT_DIR/backend/src/interfaces/http/controllers"
if [ -d "$CTRL_DIR" ]; then
  CTRL_REPO_MATCHES=$(grep -rnE '#include\s+"infrastructure/repositories/' "$CTRL_DIR" 2>/dev/null || true)
  if [ -n "$CTRL_REPO_MATCHES" ]; then
    echo "❌ Forbidden direct repository include in controller (route via application/* usecases):"
    echo "$CTRL_REPO_MATCHES"
    exit 1
  fi
fi

# Enforce ADR-006: ban mf_sql_bind_f64 in repositories
if [ -d "$REPO_DIR" ]; then
  F64_BIND_MATCHES=$(grep -rn 'mf_sql_bind_f64' "$REPO_DIR" 2>/dev/null || true)
  if [ -n "$F64_BIND_MATCHES" ]; then
    echo "❌ Forbidden mf_sql_bind_f64 call in repositories (ADR-006 requires string/decimal bindings):"
    echo "$F64_BIND_MATCHES"
    exit 1
  fi
fi

# Enforce modular monolith boundaries around services/ai/
AI_DIR="$ROOT_DIR/backend/src/services/ai"
if [ -d "$AI_DIR" ]; then
  AI_IFACE_MATCHES=$(grep -rnE '#include\s+"interfaces/' "$AI_DIR" 2>/dev/null || true)
  if [ -n "$AI_IFACE_MATCHES" ]; then
    echo "❌ Forbidden interface include inside services/ai/:"
    echo "$AI_IFACE_MATCHES"
    exit 1
  fi
fi

INFRA_DIR="$ROOT_DIR/backend/src/infrastructure"
if [ -d "$INFRA_DIR" ]; then
  INFRA_AI_MATCHES=$(grep -rnE '#include\s+"services/ai/' "$INFRA_DIR" 2>/dev/null || true)
  if [ -n "$INFRA_AI_MATCHES" ]; then
    echo "❌ Forbidden services/ai/ include inside infrastructure/:"
    echo "$INFRA_AI_MATCHES"
    exit 1
  fi
fi

CORE_DIR="$ROOT_DIR/backend/src/core"
if [ -d "$CORE_DIR" ]; then
  CORE_AI_MATCHES=$(grep -rnE '#include\s+"services/ai/' "$CORE_DIR" 2>/dev/null | grep -v "^$CORE_DIR/scheduler/" || true)
  if [ -n "$CORE_AI_MATCHES" ]; then
    echo "❌ Forbidden services/ai/ include inside core/ (outside scheduler/):"
    echo "$CORE_AI_MATCHES"
    exit 1
  fi
fi

if [ -d "$CTRL_DIR" ]; then
  CTRL_AI_MATCHES=$(grep -rnE '#include\s+"services/ai/' "$CTRL_DIR" 2>/dev/null \
    | grep -vE "^$CTRL_DIR/(ai_controller|ai_mcp_controller|ai_news_controller|holding_import_controller|im_bot_controller|mcp_server_controller)\.c:" \
    || true)
  if [ -n "$CTRL_AI_MATCHES" ]; then
    echo "❌ Forbidden services/ai/ include inside non-AI controller:"
    echo "$CTRL_AI_MATCHES"
    exit 1
  fi
fi

echo "✅ DB JSON stringification and unified SQL builder contract checks passed."
exit 0

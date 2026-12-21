#!/usr/bin/env bash
# scripts/check_openapi_contract.sh — OpenAPI 3.1.0 contract & CI route coverage gate
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
SPEC_PATH="$ROOT_DIR/docs/openapi/openapi.yaml"
CONTROLLERS_DIR="$ROOT_DIR/backend/src/interfaces/http/controllers"
GEN_SCRIPT="$SCRIPT_DIR/generate_openapi_types.py"
QUIET="${MINEFOLIO_QUIET:-0}"

while [ "$#" -gt 0 ]; do
  case "$1" in
    -q|--quiet)   QUIET=1; shift ;;
    -v|--verbose) QUIET=0; shift ;;
    -h|--help)
      echo "Usage: $(basename "$0") [-q|--quiet|-v|--verbose]"
      exit 0 ;;
    *)
      echo "[openapi] ERROR: unknown argument: $1" >&2
      exit 2 ;;
  esac
done

[ -f "$SPEC_PATH" ] || {
  echo "[openapi] FAIL: missing OpenAPI specification: $SPEC_PATH" >&2
  exit 1
}

python3 - "$SPEC_PATH" "$CONTROLLERS_DIR" "$QUIET" <<'PY'
import re
import sys
from pathlib import Path
import yaml

spec_path = Path(sys.argv[1])
ctrl_dir = Path(sys.argv[2])
quiet = sys.argv[3] == "1"

spec = yaml.safe_load(spec_path.read_text(encoding="utf-8"))
if not isinstance(spec, dict):
    print("[openapi] FAIL: specification root must be a mapping", file=sys.stderr)
    sys.exit(1)

openapi_ver = str(spec.get("openapi", ""))
if not openapi_ver.startswith("3.1."):
    print(f"[openapi] FAIL: expected OpenAPI 3.1.x, found '{openapi_ver}'", file=sys.stderr)
    sys.exit(1)

paths = spec.get("paths") or {}
components = spec.get("components") or {}
if not paths or not components.get("schemas"):
    print("[openapi] FAIL: missing paths or components.schemas", file=sys.stderr)
    sys.exit(1)

# 1. Extract all /api/* routes from backend C controllers (string-aware balanced parens)
ROUTE_START_RE = re.compile(r"csilk_app_(get|post|put|delete|patch)(?:_ext)?\s*\(")
STRING_LIT_RE = re.compile(r'"((?:[^"\\]|\\.)*)"')

def structural(route: str) -> str:
    return re.sub(r"(?::|\{)[^/}]+(?:\})?", "{}", route)

backend_routes: dict[tuple[str, str], str] = {}
for c_file in sorted(ctrl_dir.glob("*.c")):
    src = c_file.read_text(encoding="utf-8")
    for m in ROUTE_START_RE.finditer(src):
        method = m.group(1).upper()
        i = m.end()
        depth = 1
        in_str = False
        esc = False
        n = len(src)
        while i < n and depth > 0:
            ch = src[i]
            if in_str:
                if esc:
                    esc = False
                elif ch == "\\":
                    esc = True
                elif ch == '"':
                    in_str = False
            else:
                if ch == '"':
                    in_str = True
                elif ch == "(":
                    depth += 1
                elif ch == ")":
                    depth -= 1
            i += 1
        args_text = src[m.end() : i - 1]
        lits = [sm.group(1) for sm in STRING_LIT_RE.finditer(args_text)]
        if not lits or not lits[0].startswith("/api/"):
            continue
        backend_routes[(method, structural(lits[0]))] = f"{c_file.name}: {lits[0]}"

# 2. Extract routes and validate structural/reference/parameter integrity in OpenAPI spec
HTTP_METHODS = {"get", "post", "put", "delete", "patch"}
spec_routes: dict[tuple[str, str], str] = {}
seen_op_ids: dict[str, str] = {}
errors: list[str] = []

def resolve_ref(ref: str) -> bool:
    if not isinstance(ref, str) or not ref.startswith("#/"):
        return False
    cur = spec
    for part in ref[2:].split("/"):
        if not isinstance(cur, dict) or part not in cur:
            return False
        cur = cur[part]
    return True

def walk_refs(node):
    if isinstance(node, dict):
        if "$ref" in node and not resolve_ref(node["$ref"]):
            errors.append(f"unresolved $ref: {node['$ref']}")
        for v in node.values():
            walk_refs(v)
    elif isinstance(node, list):
        for item in node:
            walk_refs(item)

walk_refs(spec)

for raw_path, path_item in paths.items():
    if not isinstance(path_item, dict):
        errors.append(f"path item must be an object: {raw_path}")
        continue
    tmpl_params = set(re.findall(r"\{([^}]+)\}", raw_path))
    shared_path_params = {
        p.get("name"): p
        for p in (path_item.get("parameters") or [])
        if isinstance(p, dict) and p.get("in") == "path" and p.get("required") is True
    }
    for m_key, op in path_item.items():
        if m_key not in HTTP_METHODS:
            continue
        method = m_key.upper()
        spec_routes[(method, structural(raw_path))] = raw_path
        if not isinstance(op, dict):
            errors.append(f"operation must be an object: {method} {raw_path}")
            continue
        op_id = op.get("operationId")
        if not op_id or not isinstance(op_id, str):
            errors.append(f"missing operationId: {method} {raw_path}")
        elif op_id in seen_op_ids:
            errors.append(f"duplicate operationId '{op_id}': {method} {raw_path} vs {seen_op_ids[op_id]}")
        else:
            seen_op_ids[op_id] = f"{method} {raw_path}"
        if not op.get("summary"):
            errors.append(f"missing summary: {method} {raw_path}")
        if not op.get("tags"):
            errors.append(f"missing tags: {method} {raw_path}")
        if not op.get("responses"):
            errors.append(f"missing responses: {method} {raw_path}")

        op_path_params = dict(shared_path_params)
        for p in (op.get("parameters") or []):
            if isinstance(p, dict) and p.get("in") == "path" and p.get("required") is True:
                op_path_params[p.get("name")] = p
        missing_p = sorted(tmpl_params - set(op_path_params))
        if missing_p:
            errors.append(f"missing required path parameter(s) {missing_p} on {method} {raw_path}")

missing_routes = sorted(set(backend_routes) - set(spec_routes))
extra_routes = sorted(set(spec_routes) - set(backend_routes))

if missing_routes:
    errors.append(
        "undocumented backend /api/* route(s):\n  "
        + "\n  ".join(f"{m} {backend_routes[(m, p)]}" for m, p in missing_routes)
    )
if extra_routes:
    errors.append(
        "stale OpenAPI route(s) absent from backend controllers:\n  "
        + "\n  ".join(f"{m} {spec_routes[(m, p)]}" for m, p in extra_routes)
    )

if errors:
    print("[openapi] FAIL:\n" + "\n".join(errors), file=sys.stderr)
    sys.exit(1)

if not quiet:
    print(
        f"[openapi] PASS: OpenAPI {openapi_ver} valid, "
        f"{len(spec_routes)}/{len(backend_routes)} /api/* routes covered, "
        f"{len(components['schemas'])} schemas."
    )
PY

if [ "$QUIET" -eq 1 ]; then
  python3 "$GEN_SCRIPT" --check >/dev/null
  python3 "$SCRIPT_DIR/generate_openapi_json.py" --check >/dev/null
else
  python3 "$GEN_SCRIPT" --check
  python3 "$SCRIPT_DIR/generate_openapi_json.py" --check
fi

#!/usr/bin/env python3
"""Deterministic OpenAPI 3.1.0 -> TypeScript type generator for Minefolio frontend."""

from __future__ import annotations

import argparse
from pathlib import Path
import sys
import yaml

ROOT_DIR = Path(__file__).resolve().parent.parent
SPEC_PATH = ROOT_DIR / "docs" / "openapi" / "openapi.yaml"
OUT_PATH = ROOT_DIR / "frontend" / "src" / "types" / "openapi.generated.ts"
HTTP_METHODS = ("get", "post", "put", "patch", "delete")


def schema_to_ts(schema: dict, indent: int = 0) -> str:
    """Convert an OpenAPI 3.1 schema node into Prettier-compatible TypeScript."""
    if "$ref" in schema:
        ref_name = schema["$ref"].rsplit("/", 1)[-1]
        return f"Oa{ref_name}"

    if "enum" in schema:
        vals = [f"'{v}'" if isinstance(v, str) else str(v).lower() for v in schema["enum"]]
        joined = " | ".join(vals)
        if len(joined) <= 98:
            return joined
        pad = " " * (indent + 2)
        return "\n" + "\n".join(f"{pad}| {v}" for v in vals)

    t = schema.get("type")
    if isinstance(t, list):
        parts = [schema_to_ts({**schema, "type": item}, indent) for item in t]
        return " | ".join(parts)

    if t == "integer" or t == "number":
        return "number"
    if t == "string":
        return "string"
    if t == "boolean":
        return "boolean"
    if t == "null":
        return "null"

    if t == "array":
        items = schema.get("items", {})
        item_ts = schema_to_ts(items, indent)
        if "\n" in item_ts or " | " in item_ts:
            return f"Array<{item_ts}>"
        return f"{item_ts}[]"

    if t == "object" or "properties" in schema:
        props = schema.get("properties") or {}
        if not props:
            return "Record<string, unknown>"
        req = set(schema.get("required") or [])
        pad = " " * (indent + 2)
        close_pad = " " * indent
        lines = ["{"]
        for k, v in props.items():
            opt = "" if k in req else "?"
            val_ts = schema_to_ts(v, indent + 2)
            lines.append(f"{pad}{k}{opt}: {val_ts}")
        lines.append(f"{close_pad}}}")
        return "\n".join(lines)

    return "unknown"


def render_ts(spec: dict) -> str:
    out: list[str] = [
        "// AUTO-GENERATED from docs/openapi/openapi.yaml — do not edit by hand.",
        "// Regenerate with: python3 scripts/generate_openapi_types.py",
        "",
    ]

    schemas: dict[str, dict] = spec.get("components", {}).get("schemas", {})
    for name, schema in schemas.items():
        ts_name = f"Oa{name}"
        if (schema.get("type") == "object" or "properties" in schema) and schema.get("properties"):
            body = schema_to_ts(schema, 0)
            out.append(f"export interface {ts_name} {body}")
        else:
            rhs = schema_to_ts(schema, 0)
            prefix = f"export type {ts_name} ="
            if rhs.startswith("\n"):
                out.append(f"{prefix}{rhs}")
            elif len(prefix) + 1 + len(rhs) > 100:
                out.append(f"{prefix}\n  {rhs}")
            else:
                out.append(f"{prefix} {rhs}")
        out.append("")

    out.append("export type OpenApiHttpMethod = 'GET' | 'POST' | 'PUT' | 'PATCH' | 'DELETE'")
    out.append("")
    out.append("export interface OpenApiPaths {")
    paths: dict[str, dict] = spec.get("paths", {})
    for path in sorted(paths):
        path_item = paths[path]
        methods = [m.upper() for m in HTTP_METHODS if m in path_item]
        rhs = " | ".join(f"'{m}'" for m in methods)
        line = f"  '{path}': {rhs}"
        if len(line) > 100:
            out.append(f"  '{path}':")
            out.append("\n".join(f"    | '{m}'" for m in methods))
        else:
            out.append(line)
    out.append("}")
    out.append("")
    return "\n".join(out)


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate TS types from OpenAPI 3.1 spec")
    parser.add_argument(
        "--check",
        action="store_true",
        help="Verify existing generated file matches OpenAPI spec without writing",
    )
    args = parser.parse_args()

    if not SPEC_PATH.is_file():
        print(f"[openapi-types] ERROR: missing spec at {SPEC_PATH}", file=sys.stderr)
        return 2

    spec = yaml.safe_load(SPEC_PATH.read_text(encoding="utf-8"))
    rendered = render_ts(spec)

    if args.check:
        if not OUT_PATH.is_file():
            print(f"[openapi-types] FAIL: missing generated file {OUT_PATH}", file=sys.stderr)
            return 1
        existing = OUT_PATH.read_text(encoding="utf-8")
        if existing != rendered:
            print(
                f"[openapi-types] FAIL: {OUT_PATH.relative_to(ROOT_DIR)} is out of sync with "
                "docs/openapi/openapi.yaml. Run: python3 scripts/generate_openapi_types.py",
                file=sys.stderr,
            )
            return 1
        print(f"[openapi-types] PASS: {OUT_PATH.relative_to(ROOT_DIR)} is in sync.")
        return 0

    OUT_PATH.parent.mkdir(parents=True, exist_ok=True)
    OUT_PATH.write_text(rendered, encoding="utf-8")
    line_count = len(rendered.splitlines())
    print(f"[openapi-types] Wrote {OUT_PATH.relative_to(ROOT_DIR)} ({line_count} lines)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

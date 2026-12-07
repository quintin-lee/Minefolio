#!/usr/bin/env python3
"""Deterministic OpenAPI 3.1.0 YAML -> JSON generator for the runtime endpoint."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys
import yaml

ROOT_DIR = Path(__file__).resolve().parent.parent
SPEC_PATH = ROOT_DIR / "docs" / "openapi" / "openapi.yaml"
OUT_PATH = ROOT_DIR / "docs" / "openapi" / "openapi.json"


def render_json(spec: dict) -> str:
    """Compact, UTF-8 (unescape CJK/emoji) JSON with stable key order."""
    return json.dumps(spec, ensure_ascii=False, separators=(",", ":")) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate runtime OpenAPI 3.1 JSON")
    parser.add_argument(
        "--check",
        action="store_true",
        help="Verify the generated file matches the YAML spec without writing",
    )
    args = parser.parse_args()

    if not SPEC_PATH.is_file():
        print(f"[openapi-json] ERROR: missing spec at {SPEC_PATH}", file=sys.stderr)
        return 2

    spec = yaml.safe_load(SPEC_PATH.read_text(encoding="utf-8"))
    if not isinstance(spec, dict) or not str(spec.get("openapi", "")).startswith("3.1."):
        print("[openapi-json] ERROR: canonical spec must be OpenAPI 3.1.x", file=sys.stderr)
        return 2
    rendered = render_json(spec)

    if args.check:
        if not OUT_PATH.is_file():
            print(f"[openapi-json] FAIL: missing generated file {OUT_PATH}", file=sys.stderr)
            return 1
        if OUT_PATH.read_text(encoding="utf-8") != rendered:
            print(
                f"[openapi-json] FAIL: {OUT_PATH.relative_to(ROOT_DIR)} is out of sync with "
                "docs/openapi/openapi.yaml. Run: python3 scripts/generate_openapi_json.py",
                file=sys.stderr,
            )
            return 1
        print(
            f"[openapi-json] PASS: {OUT_PATH.relative_to(ROOT_DIR)} matches "
            "docs/openapi/openapi.yaml"
        )
        return 0

    OUT_PATH.write_text(rendered, encoding="utf-8")
    print(f"[openapi-json] wrote {OUT_PATH.relative_to(ROOT_DIR)} ({len(rendered)} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

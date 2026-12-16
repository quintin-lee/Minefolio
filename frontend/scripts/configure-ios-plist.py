#!/usr/bin/env python3
"""Configure and verify iOS Info.plist settings for Minefolio Capacitor builds."""

from __future__ import annotations

import argparse
import json
import os
import plistlib
import re
import sys
from pathlib import Path

FACE_ID_USAGE = 'Minefolio uses Face ID to verify your identity for passwordless sign-in.'
DISPLAY_NAME = 'Minefolio'
BUILD_NUMBER_RE = re.compile(r'^\d+(\.\d+)*$')


def resolve_version(version_arg: str | None, package_json_path: str | None) -> str | None:
    """Resolve CFBundleShortVersionString from CLI override or package.json."""
    if version_arg:
        return version_arg.strip()
    if not package_json_path:
        return None
    pkg_path = Path(package_json_path)
    if not pkg_path.is_file():
        raise FileNotFoundError(f'package.json not found: {pkg_path}')
    data = json.loads(pkg_path.read_text(encoding='utf-8'))
    ver = str(data.get('version', '')).strip()
    if not ver:
        raise ValueError(f'missing version field in {pkg_path}')
    return ver


def resolve_allow_local_networking(flag: bool) -> bool:
    """Resolve whether NSAllowsLocalNetworking should be enabled."""
    if flag:
        return True
    for env_key in ('CAP_ALLOW_LOCAL_NETWORKING', 'CAP_ALLOW_CLEARTEXT'):
        if os.environ.get(env_key, '').strip().lower() == 'true':
            return True
    return False


def validate_build_number(value: str) -> str:
    """Ensure CFBundleVersion is numeric or dot-separated integers."""
    trimmed = value.strip()
    if not BUILD_NUMBER_RE.match(trimmed):
        raise ValueError(
            f'invalid --build-number {value!r}: expected numeric or dot-separated integers'
        )
    return trimmed


def configure_plist(
    plist_path: Path,
    expected_version: str | None,
    build_number: str | None,
    allow_local_networking: bool,
) -> None:
    """Update Info.plist idempotently with Minefolio iOS requirements."""
    with plist_path.open('rb') as fh:
        plist = plistlib.load(fh)

    if not isinstance(plist, dict):
        raise ValueError(f'unexpected plist root type: {type(plist).__name__}')

    plist['NSFaceIDUsageDescription'] = FACE_ID_USAGE
    plist['CFBundleDisplayName'] = DISPLAY_NAME
    plist['ITSAppUsesNonExemptEncryption'] = False

    if expected_version is not None:
        plist['CFBundleShortVersionString'] = expected_version

    if build_number is not None:
        plist['CFBundleVersion'] = validate_build_number(build_number)
    else:
        existing_build = str(plist.get('CFBundleVersion', '')).strip()
        if not existing_build or not BUILD_NUMBER_RE.match(existing_build):
            plist['CFBundleVersion'] = '1'

    ats = plist.get('NSAppTransportSecurity')
    if ats is not None and not isinstance(ats, dict):
        raise ValueError('NSAppTransportSecurity must be a dict if present')
    ats_dict = dict(ats) if isinstance(ats, dict) else {}
    ats_dict.pop('NSAllowsArbitraryLoads', None)

    if allow_local_networking:
        ats_dict['NSAllowsLocalNetworking'] = True
        plist['NSAppTransportSecurity'] = ats_dict
    else:
        ats_dict.pop('NSAllowsLocalNetworking', None)
        if ats_dict:
            plist['NSAppTransportSecurity'] = ats_dict
        else:
            plist.pop('NSAppTransportSecurity', None)

    with plist_path.open('wb') as fh:
        plistlib.dump(plist, fh, fmt=plistlib.FMT_XML, sort_keys=True)


def verify_plist(
    plist_path: Path,
    expected_version: str | None,
    allow_local_networking: bool,
) -> list[str]:
    """Return a list of validation errors for the given Info.plist."""
    with plist_path.open('rb') as fh:
        plist = plistlib.load(fh)

    errors: list[str] = []
    if not isinstance(plist, dict):
        return [f'unexpected plist root type: {type(plist).__name__}']

    face_id = plist.get('NSFaceIDUsageDescription')
    if not isinstance(face_id, str) or not face_id.strip():
        errors.append('NSFaceIDUsageDescription must be a non-empty string')

    display_name = plist.get('CFBundleDisplayName')
    if display_name != DISPLAY_NAME:
        errors.append(f'CFBundleDisplayName must be {DISPLAY_NAME!r}, got {display_name!r}')

    non_exempt = plist.get('ITSAppUsesNonExemptEncryption')
    if non_exempt is not False:
        errors.append(f'ITSAppUsesNonExemptEncryption must be False, got {non_exempt!r}')

    if expected_version is not None:
        short_ver = plist.get('CFBundleShortVersionString')
        if short_ver != expected_version:
            errors.append(
                f'CFBundleShortVersionString must be {expected_version!r}, got {short_ver!r}'
            )

    ats = plist.get('NSAppTransportSecurity')
    ats_dict = ats if isinstance(ats, dict) else {}
    if ats is not None and not isinstance(ats, dict):
        errors.append('NSAppTransportSecurity must be a dict if present')

    if ats_dict.get('NSAllowsArbitraryLoads') is True:
        errors.append('NSAppTransportSecurity.NSAllowsArbitraryLoads must not be True')

    actual_local = ats_dict.get('NSAllowsLocalNetworking')
    if allow_local_networking:
        if actual_local is not True:
            errors.append(
                f'NSAppTransportSecurity.NSAllowsLocalNetworking must be True, got {actual_local!r}'
            )
    else:
        if actual_local is True:
            errors.append(
                'NSAppTransportSecurity.NSAllowsLocalNetworking must not be enabled in strict mode'
            )

    return errors


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description='Configure or verify Capacitor iOS Info.plist for Minefolio.'
    )
    parser.add_argument('--plist', required=True, help='Path to Info.plist')
    parser.add_argument('--package-json', help='Path to frontend/package.json')
    parser.add_argument('--version', help='Override CFBundleShortVersionString')
    parser.add_argument(
        '--build-number',
        help='Set CFBundleVersion (numeric or dot-separated integers)',
    )
    parser.add_argument(
        '--allow-local-networking',
        action='store_true',
        help='Enable NSAllowsLocalNetworking for LAN HTTP debugging',
    )
    parser.add_argument(
        '--verify',
        action='store_true',
        help='Read-only verification of Info.plist requirements',
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(sys.argv[1:] if argv is None else argv)
    plist_path = Path(args.plist)
    if not plist_path.is_file():
        print(f'[ios-plist] ERROR: Info.plist not found: {plist_path}', file=sys.stderr)
        return 1

    try:
        expected_version = resolve_version(args.version, args.package_json)
        allow_local = resolve_allow_local_networking(args.allow_local_networking)
        if args.verify:
            errors = verify_plist(plist_path, expected_version, allow_local)
            if errors:
                for err in errors:
                    print(f'[ios-plist] FAIL: {err}', file=sys.stderr)
                return 1
            print(
                f'[ios-plist] PASS: {plist_path} verified '
                f'(version={expected_version or "unchecked"}, localNetworking={allow_local})'
            )
            return 0

        configure_plist(plist_path, expected_version, args.build_number, allow_local)
        print(
            f'[ios-plist] Configured {plist_path} '
            f'(version={expected_version or "unchanged"}, localNetworking={allow_local})'
        )
        return 0
    except Exception as exc:  # noqa: BLE001
        print(f'[ios-plist] ERROR: {exc}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())

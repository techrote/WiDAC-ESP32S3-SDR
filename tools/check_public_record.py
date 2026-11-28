#!/usr/bin/env python3
"""Scan candidate public files and nested ZIPs against local owner credentials.

Only JSON values under ssid/password keys become patterns. No credential value
is printed or written. Git's public-file inventory excludes ignored build/private
paths. This local check never accesses a device, network or credential service.
"""
from __future__ import annotations
import argparse
import hashlib
import io
import json
import pathlib
import subprocess
import zipfile


def secret_values(value):
    if isinstance(value, dict):
        for key, child in value.items():
            if key.lower() in ("ssid", "password") and isinstance(child, str) and child:
                yield child
            else:
                yield from secret_values(child)
    elif isinstance(value, list):
        for child in value:
            yield from secret_values(child)


def patterns(directory):
    result = set()
    for path in directory.rglob("*.json"):
        for value in secret_values(json.loads(path.read_text(encoding="utf-8-sig"))):
            result.update((value.encode(), value.encode("utf-16le"),
                           value.encode().hex().encode(), value.encode().hex().upper().encode(),
                           json.dumps(value, ensure_ascii=True)[1:-1].encode()))
    if not result:
        raise ValueError("No credential patterns loaded; refusing an empty check")
    return result


def scan(root, private):
    needles = patterns(private)
    names = set(subprocess.check_output(
        ["git", "-C", str(root), "ls-files", "-z", "--cached", "--others", "--exclude-standard"]
    ).decode().rstrip("\0").split("\0")) - {""}
    inspected = total_bytes = archives = 0
    failures = []

    def inspect(label, payload, depth=0):
        nonlocal inspected, total_bytes, archives
        inspected += 1
        total_bytes += len(payload)
        if any(needle in payload for needle in needles):
            failures.append(label)
        if zipfile.is_zipfile(io.BytesIO(payload)):
            archives += 1
            if depth >= 5:
                raise ValueError("Archive nesting exceeds review bound")
            with zipfile.ZipFile(io.BytesIO(payload)) as archive:
                for member in archive.infolist():
                    if member.is_dir():
                        continue
                    if member.file_size > 256_000_000:
                        raise ValueError("Archive member exceeds review bound")
                    inspect(label + "!" + member.filename, archive.read(member), depth + 1)

    inventory = []
    for name in sorted(names):
        path = root / name
        if not path.resolve().is_relative_to(root):
            raise ValueError("Candidate path escapes checkout")
        if any(part in ("private-config", "private-backups", ".pio", "__pycache__")
               for part in pathlib.PurePosixPath(name).parts):
            raise ValueError("Private/build path in public inventory")
        data = path.read_bytes()
        inspect(name, data)
        inventory.append({"path": name, "sha256": hashlib.sha256(data).hexdigest()})
    receipt = {"schema": "widac-public-record-scan/1", "status": "FAIL" if failures else "PASS",
               "candidate_files": len(names), "expanded_files_checked": inspected,
               "expanded_bytes_checked": total_bytes, "zip_archives_checked": archives,
               "credential_variants_checked": len(needles), "matching_paths": failures,
               "scope": "Local ssid/password variants only; no credential values retained",
               "inventory_sha256": hashlib.sha256(json.dumps(inventory, sort_keys=True).encode()).hexdigest()}
    return receipt


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--private-config", required=True, type=pathlib.Path)
    args = parser.parse_args()
    receipt = scan(pathlib.Path(__file__).resolve().parents[1], args.private_config)
    print(json.dumps(receipt))
    raise SystemExit(0 if receipt["status"] == "PASS" else 1)

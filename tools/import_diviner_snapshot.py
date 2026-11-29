#!/usr/bin/env python3
"""Import a focused, tracked source snapshot; never read devices or build caches.

An explicit commit and repository checkout are required. Original file bytes and
upstream Git blob identities are retained in provenance/source-snapshot.json.
This is a one-way recording utility, not a firmware builder or flash command.
"""
from __future__ import annotations

import argparse
import ast
import hashlib
import json
import pathlib
import subprocess

ORIGIN = "https://github.com/techrote/cyd-diviner"
DESTINATION = pathlib.Path(__file__).resolve().parents[1]


def git(root, *args):
    return subprocess.check_output(["git", "-C", str(root), *args])


def import_snapshot(source, revision):
    commit = git(source, "rev-parse", "--verify", revision + "^{commit}").decode().strip()
    names = set(git(source, "ls-tree", "-r", "--name-only", commit).decode().splitlines())
    selected = {n for n in names if n.startswith(("experiments/sdr/", "experiments/sdr-metal/"))}
    selected |= {n for n in names if n.startswith("tools/perf/") and
                 pathlib.PurePosixPath(n).name.startswith(("sdr_", "test_sdr_", "SDR", "plan-sdr"))}
    selected |= {n for n in names if n in {
        "src/perf_audio_core.cpp", "src/perf_audio_core.h",
        "tools/perf/audio_mvp_simulate.py", "tools/perf/test_audio_mvp_simulate.py",
        "tools/perf/test_audio_core.cpp", "tools/perf/requirements.txt",
        "tools/perf/analysis-requirements.txt"}}
    # Preserve the local-module closure without copying the ordinary firmware.
    pending = list(selected)
    while pending:
        name = pending.pop()
        if not name.endswith(".py"):
            continue
        data = git(source, "show", f"{commit}:{name}")
        for node in ast.walk(ast.parse(data, filename=name)):
            modules = ([node.module] if isinstance(node, ast.ImportFrom) else
                       [alias.name for alias in node.names] if isinstance(node, ast.Import) else [])
            for module in modules:
                if not module:
                    continue
                dependency = str(pathlib.PurePosixPath(name).parent / (module.split(".")[0] + ".py"))
                if dependency in names and dependency not in selected:
                    selected.add(dependency)
                    pending.append(dependency)
    mapping = {name: name for name in selected}
    mapping["LICENSES/Diviner-MIT.txt"] = "LICENSE"
    receipt = {"schema": "widac-source-snapshot/1", "origin_repository": ORIGIN,
               "origin_commit": commit,
               "scope": "Focused source copy, not firmware/image attestation or physical execution",
               "files": {}}
    manifest = DESTINATION / "provenance/source-snapshot.json"
    if manifest.exists():
        raise ValueError("Historical source manifest already exists; verify the frozen baseline instead of re-importing over active source")
    for destination, name in sorted(mapping.items()):
        if (DESTINATION / destination).exists():
            raise ValueError("Source destination already exists: " + destination)
    for destination, name in sorted(mapping.items()):
        data = git(source, "show", f"{commit}:{name}")
        path = DESTINATION / destination
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        receipt["files"][destination] = {
            "origin_path": name,
            "git_blob": git(source, "rev-parse", f"{commit}:{name}").decode().strip(),
            "sha256": hashlib.sha256(data).hexdigest(), "bytes": len(data),
            "url": f"{ORIGIN}/blob/{commit}/{name}"}
    manifest = DESTINATION / "provenance/source-snapshot.json"
    manifest.parent.mkdir(parents=True, exist_ok=True)
    manifest.write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    return {"commit": commit, "copied_files": len(mapping)}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-checkout", required=True, type=pathlib.Path)
    parser.add_argument("--revision", required=True)
    args = parser.parse_args()
    print(json.dumps(import_snapshot(args.source_checkout, args.revision)))

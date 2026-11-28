#!/usr/bin/env python3
"""Collect clean-checkout build provenance; never open a device or flash."""
import argparse
import hashlib
import json
import pathlib
import shutil
import subprocess

ROOT = pathlib.Path(__file__).resolve().parents[1]
SDK = "b774170ff46c393eeb5e495ea37936038d3f4f4f"


def cmd(*args):
    return subprocess.check_output(args, text=True).strip()


def digest(path):
    with path.open("rb") as stream:
        return {"bytes": path.stat().st_size, "sha256": hashlib.file_digest(stream, "sha256").hexdigest()}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--sdk", required=True, type=pathlib.Path)
    p.add_argument("--build", required=True, type=pathlib.Path)
    p.add_argument("--output", required=True, type=pathlib.Path)
    p.add_argument("--project", required=True)
    p.add_argument("--target", choices=("esp32", "esp32s3"), required=True)
    p.add_argument("--app", required=True)
    args = p.parse_args()
    sdk = cmd("git", "-C", str(args.sdk), "rev-parse", "HEAD")
    if sdk != SDK:
        raise SystemExit("Unexpected SDK identity")
    source = cmd("git", "-C", str(ROOT), "rev-parse", "HEAD")
    tree = cmd("git", "-C", str(ROOT), "rev-parse", "HEAD^{tree}")
    dirty = cmd("git", "-C", str(ROOT), "status", "--porcelain=v1", "--untracked-files=all")
    if dirty:
        raise SystemExit("Build receipt requires a clean active source checkout: " + dirty)
    subs = subprocess.check_output(["git", "-C", str(args.sdk), "submodule", "status", "--recursive"], text=True).splitlines()
    if any(line.startswith(("-", "+", "U")) for line in subs):
        raise SystemExit("SDK submodule mismatch")
    names = [args.app + ".bin", args.app + ".elf", args.app + ".map",
             "bootloader/bootloader.bin", "partition_table/partition-table.bin",
             "flasher_args.json", "config/sdkconfig.h", "project_description.json"]
    for name in names:
        if not (args.build / name).is_file():
            raise SystemExit("Missing expected build output: " + name)
    compiler = shutil.which("xtensa-" + args.target + "-elf-gcc") or shutil.which("xtensa-esp-elf-gcc")
    if compiler is None:
        raise SystemExit("Cannot identify compiler")
    args.output.mkdir(parents=True, exist_ok=False)
    receipt = {
        "schema": "widac-ci-build/1", "status": "BUILD_ONLY_NOT_AUTHORIZED_FOR_FLASH",
        "source_commit": source, "source_tree": tree, "source_dirty": False,
        "sdk_commit": sdk, "sdk_submodules": subs, "project": args.project,
        "target": args.target,
        "compiler": cmd(compiler, "--version"),
        "scope": "Independent compilation and artifact identity only; no physical, RF or audio claim",
        "files": {}
    }
    for name in names:
        src = args.build / name
        dst = args.output / name
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, dst)
        receipt["files"][name] = digest(dst)
    (args.output / "build-receipt.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(receipt, sort_keys=True))


if __name__ == "__main__":
    main()

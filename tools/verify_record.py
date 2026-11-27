#!/usr/bin/env python3
"""Verify recorded source/evidence bytes without accessing hardware or network."""
import argparse
import hashlib
import json
import pathlib
import re
import subprocess

root = pathlib.Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
mode = parser.add_mutually_exclusive_group()
mode.add_argument("--git-ref", help="Read exact committed bytes rather than worktree files")
mode.add_argument("--index", action="store_true", help="Verify bytes staged for commit")
args = parser.parse_args()


def read(relative):
    if args.git_ref or args.index:
        ref = "" if args.index else args.git_ref
        return subprocess.check_output(["git", "-C", str(root), "show", f"{ref}:{relative}"])
    return (root / relative).read_bytes()


checked = 0
for name in ("source-snapshot.json", "evidence-snapshot.json"):
    manifest = root / "provenance" / name
    if not manifest.exists():
        raise SystemExit("Missing provenance manifest: " + name)
    data = json.loads(read("provenance/" + name))
    for relative, expected in data["files"].items():
        path = root / relative
        if not path.resolve().is_relative_to(root):
            raise SystemExit("Path escapes checkout: " + relative)
        actual = read(relative)
        if len(actual) != expected["bytes"] or hashlib.sha256(actual).hexdigest() != expected["sha256"]:
            raise SystemExit("Recorded bytes differ: " + relative)
        checked += 1
links = 0
documents = [root / "README.md", root / "COPYING.md", root / "evidence/README.md", *root.glob("docs/*.md")]
for document in documents:
    relative_document = document.relative_to(root).as_posix()
    for target in re.findall(r"\]\(([^)]+)\)", read(relative_document).decode("utf-8")):
        if target.startswith(("https://", "http://", "#")):
            continue
        path = (document.parent / target.split("#", 1)[0]).resolve()
        if not path.is_relative_to(root) or not path.is_file():
            raise SystemExit("Broken local document link in " + relative_document + ": " + target)
        links += 1
print(json.dumps({"schema": "widac-record-verification/1", "status": "PASS", "files_checked": checked,
                  "local_document_links_checked": links,
                  "byte_source": "INDEX" if args.index else args.git_ref or "WORKTREE",
                  "scope": "File integrity only; no firmware execution or physical RF assertion"}))

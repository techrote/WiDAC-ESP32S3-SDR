#!/usr/bin/env python3
"""Verify recorded source/evidence bytes without accessing hardware or network."""
import argparse
import hashlib
import json
import pathlib
import posixpath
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
origin_links = 0
for required in ("source-snapshot.json", "evidence-snapshot.json"):
    if not (root / "provenance" / required).is_file():
        raise SystemExit("Missing provenance manifest: " + required)
manifests = ["source-snapshot.json", *sorted(path.name for path in (root / "provenance").glob("*evidence-snapshot.json"))]
for name in manifests:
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
        if "origin_relative_links" in expected:
            targets = {target for target in re.findall(r"\]\(([^)]+)\)", actual.decode("utf-8-sig"))
                       if not target.startswith(("https://", "http://", "#"))}
            mapping = expected["origin_relative_links"]
            if targets != set(mapping):
                raise SystemExit("Origin Markdown link map differs: " + relative)
            for target, link in mapping.items():
                original_path = posixpath.normpath(posixpath.join(posixpath.dirname(expected["origin_path"]),
                                                                target.split("#", 1)[0]))
                canonical = f"{data['origin_repository']}/blob/{data['publication_commit']}/{original_path}"
                if (link["origin_path"] != original_path or link["canonical_url"] != canonical
                        or not re.fullmatch(r"[0-9a-f]{40}", link["git_object"])):
                    raise SystemExit("Invalid origin Markdown link mapping: " + relative)
                origin_links += 1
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
                  "provenance_manifests_checked": len(manifests),
                  "local_document_links_checked": links,
                  "origin_report_links_checked": origin_links,
                  "byte_source": "INDEX" if args.index else args.git_ref or "WORKTREE",
                  "scope": "File integrity only; no firmware execution or physical RF assertion"}))

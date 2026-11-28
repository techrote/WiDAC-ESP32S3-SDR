#!/usr/bin/env python3
"""Append a closed, immutable Git publication as a distinct evidence cohort.

Validate all inputs before publication. Existing files are never replaced.
Publish the manifest last; roll back newly linked files on a caught failure.
No device or network access.
"""
import argparse
import hashlib
import json
import os
import pathlib
import posixpath
import re
import tempfile

from verify_record import BASELINE, EVIDENCE, ORIGIN, Inventory, check_manifest, git, md_links, valid_path, verify

ROOT = pathlib.Path(__file__).resolve().parents[1]
NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]*\.(?:json|csv|md)")


def prepare(source, revision, names):
    commit = git(source, "rev-parse", "--verify", revision + "^{commit}").decode().strip()
    origin = Inventory(source, "ref", commit)
    manifest = {
        "schema": "widac-evidence-snapshot/1", "origin_repository": ORIGIN,
        "publication_commit": commit, "publication_state": "PINNED_COMMIT",
        "scope": "Exact selected closed analysis/receipt bytes; physical firmware origins remain inside original evidence",
        "files": {}
    }
    payloads = {}
    if not names:
        raise ValueError("Explicit evidence files required")
    for name in dict.fromkeys(names):
        if not NAME.fullmatch(name) or name.lower() == "readme.md":
            raise ValueError("Invalid evidence basename: " + name)
        relative = "evidence/" + name
        data = origin.read(relative)
        if name.endswith(".json"):
            json.loads(data)
        payloads[relative] = data
        entry = {
            "origin_path": relative, "sha256": hashlib.sha256(data).hexdigest(),
            "bytes": len(data), "url": f"{ORIGIN}/blob/{commit}/{relative}"
        }
        if name.endswith(".md"):
            links = {}
            for target in sorted(md_links(data)):
                linked = valid_path(posixpath.normpath(posixpath.join("evidence", target.split("#", 1)[0])))
                # Links may target a tree as in the original importer.
                sha = git(source, "rev-parse", "--verify", f"{commit}:{linked}").decode().strip()
                links[target] = {"origin_path": linked, "git_object": sha,
                                 "canonical_url": f"{ORIGIN}/blob/{commit}/{linked}"}
            entry["origin_relative_links"] = links
        manifest["files"][relative] = entry
    return manifest, payloads


def publish(root, name, manifest, payloads, baseline=BASELINE, link=os.link):
    root = pathlib.Path(root).resolve()
    destination = "provenance/" + name
    if not EVIDENCE.fullmatch(destination):
        raise ValueError("Choose a distinct evidence-snapshot JSON basename")
    if set(manifest["files"]) != set(payloads):
        raise ValueError("Evidence payload inventory differs")
    for relative, data in payloads.items():
        if (not re.fullmatch(r"evidence/[A-Za-z0-9][A-Za-z0-9._-]*\.(?:json|csv|md)", relative)
                or relative.lower() == "evidence/readme.md"):
            raise ValueError("Invalid evidence destination: " + relative)
        entry = manifest["files"][relative]
        if entry["bytes"] != len(data) or entry["sha256"] != hashlib.sha256(data).hexdigest():
            raise ValueError("Payload mismatch: " + relative)

    class Candidate:
        def read(self, path):
            if path == destination:
                return json.dumps(manifest).encode()
            return payloads[path]

    check_manifest(Candidate(), destination)  # Prevalidate metadata, hashes and link map.
    lock = root / ".widac-import.lock"
    lock.mkdir()  # Exclusive cooperative writer lock; do not clear another invocation's lock.
    created = []
    try:
        verify(root, baseline=baseline)
        current = Inventory(root)
        if destination in current.files:
            if (json.loads(current.read(destination)) == manifest and
                    all(current.read(p) == data for p, data in payloads.items())):
                return {"status": "UNCHANGED", "files": len(payloads), "manifest": destination}
            raise ValueError("Manifest already exists with different content: " + destination)
        for previous in current.manifests():
            claimed = set(json.loads(current.read(previous))["files"])
            if claimed.intersection(payloads):
                raise ValueError("Evidence already belongs to another cohort")
        pending = dict(payloads)
        pending[destination] = (json.dumps(manifest, indent=2, sort_keys=True) + "\n").encode()
        # Validate every destination, including ignored/untracked collisions.
        for relative in pending:
            path = root / valid_path(relative)
            if path.parent.resolve() != path.parent or not path.parent.is_dir():
                raise ValueError("Unsafe destination directory: " + relative)
            if os.path.lexists(path):
                raise ValueError("Destination already exists: " + relative)
        with tempfile.TemporaryDirectory(prefix="stage-", dir=lock) as tmp:
            staged = []
            for index, (relative, data) in enumerate(pending.items()):
                temp = pathlib.Path(tmp) / str(index)
                temp.write_bytes(data)
                staged.append((temp, root / relative))
            for temp, final in staged:  # Manifest is the last publication step.
                link(temp, final)  # Exclusive same-filesystem creation; never overwrite.
                created.append(final)
            verify(root, baseline=baseline)
        return {"status": "APPENDED", "files": len(payloads), "manifest": destination}
    except BaseException:
        for path in reversed(created):
            path.unlink()
        raise
    finally:
        lock.rmdir()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-checkout", required=True, type=pathlib.Path)
    parser.add_argument("--publication-revision", required=True)
    parser.add_argument("--extra-file", action="append", required=True)
    parser.add_argument("--extra-only", action="store_true", help="Compatibility flag; all imports append only")
    parser.add_argument("--manifest-name", required=True)
    args = parser.parse_args()
    try:
        manifest, payloads = prepare(args.source_checkout, args.publication_revision, args.extra_file)
        result = publish(ROOT, args.manifest_name, manifest, payloads)
    except (ValueError, KeyError, OSError) as exc:
        parser.exit(1, f"Evidence import rejected: {exc}\n")
    print(json.dumps(result, sort_keys=True))


if __name__ == "__main__":
    main()

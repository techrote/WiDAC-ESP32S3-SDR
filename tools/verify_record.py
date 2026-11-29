#!/usr/bin/env python3
"""Offline immutable-origin and append-only evidence verification.

The historical source lives in a Git commit, not in the editable active tree.
For ref/index modes, every inventory and byte read comes from that Git object.
"""
import argparse
import hashlib
import json
import pathlib
import posixpath
import re
import subprocess

BASELINE = "d14b172dc0c1e7890b92fce5e4be012612f34ed5"
ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCE = "provenance/source-snapshot.json"
EVIDENCE = re.compile(r"provenance/(?:[a-z0-9][a-z0-9_-]*)?evidence-snapshot\.json")
HEX40 = re.compile(r"[0-9a-f]{40}")
ORIGIN = "https://github.com/techrote/cyd-diviner"


def git(root, *args, **kwargs):
    return subprocess.check_output(["git", "-C", str(root), *args], **kwargs)


def valid_path(path):
    p = pathlib.PurePosixPath(path)
    if (not path or p.is_absolute() or p.as_posix() != path or
            any(part in ("..", ".") for part in p.parts) or "\\" in path or ":" in path):
        raise ValueError("Invalid record path: " + path)
    return path


class Inventory:
    def __init__(self, root, mode="worktree", ref=None):
        self.root = pathlib.Path(root).resolve()
        self.mode = mode
        self.ref = ref
        self.files = {}
        if mode == "ref":
            if not ref:
                raise ValueError("A Git ref is required")
            tree = git(self.root, "rev-parse", "--verify", ref + "^{tree}").decode().strip()
            for entry in git(self.root, "ls-tree", "-rz", tree).split(b"\0"):
                if not entry:
                    continue
                meta, name = entry.split(b"\t", 1)
                perm, kind, sha = meta.decode().split()
                if kind == "blob" and perm in ("100644", "100755"):
                    self.files[name.decode()] = sha
        elif mode == "index":
            for entry in git(self.root, "ls-files", "--stage", "-z").split(b"\0"):
                if not entry:
                    continue
                meta, name = entry.split(b"\t", 1)
                perm, sha, stage = meta.decode().split()
                if stage != "0":
                    raise ValueError("Unmerged index entry: " + name.decode())
                if perm in ("100644", "100755"):
                    self.files[name.decode()] = sha
        elif mode == "worktree":
            for name in git(self.root, "ls-files", "-z", "--cached", "--others",
                            "--exclude-standard").decode().split("\0"):
                if name:
                    path = self.root / name
                    if path.is_file() and path.resolve() == path and not path.is_symlink():
                        self.files[name] = None
        else:
            raise ValueError("Unknown inventory mode")

    def read(self, path):
        valid_path(path)
        if path not in self.files:
            raise ValueError("Missing regular file: " + path)
        if self.mode == "worktree":
            # Verify the bytes Git would record, not a checkout's platform-specific
            # line endings. This keeps Windows core.autocrlf checkouts equivalent
            # to the committed evidence while still detecting content edits.
            data = (self.root / path).read_bytes()
            oid = git(self.root, "hash-object", "-w", "--path=" + path, "--stdin",
                      input=data).decode().strip()
            return git(self.root, "cat-file", "blob", oid)
        return git(self.root, "cat-file", "blob", self.files[path])

    def manifests(self):
        return sorted(p for p in self.files if EVIDENCE.fullmatch(p))


def md_links(data):
    return {target for target in re.findall(r"\]\(([^)]+)\)", data.decode("utf-8-sig"))
            if not target.startswith(("https://", "http://", "#"))}


def check_manifest(inv, path, source=False):
    data = json.loads(inv.read(path))
    commit_key = "origin_commit" if source else "publication_commit"
    commit = data.get(commit_key)
    schema = "widac-source-snapshot/1" if source else "widac-evidence-snapshot/1"
    if (data.get("schema") != schema or data.get("origin_repository") != ORIGIN or
            not isinstance(commit, str) or not HEX40.fullmatch(commit) or
            (not source and data.get("publication_state") != "PINNED_COMMIT")):
        raise ValueError("Invalid manifest identity: " + path)
    entries = data.get("files")
    if not isinstance(entries, dict) or not entries:
        raise ValueError("Empty manifest: " + path)
    links = 0
    for relative, expected in entries.items():
        valid_path(relative)
        origin = valid_path(expected["origin_path"])
        if not source and (not re.fullmatch(r"evidence/[A-Za-z0-9][A-Za-z0-9._-]*\.(?:json|csv|md)", relative)
                           or origin != relative or relative == "evidence/README.md"):
            raise ValueError("Invalid evidence destination: " + relative)
        canonical = f"{ORIGIN}/blob/{commit}/{origin}"
        if expected["url"] != canonical:
            raise ValueError("Invalid origin URL: " + relative)
        actual = inv.read(relative)
        if len(actual) != expected["bytes"] or hashlib.sha256(actual).hexdigest() != expected["sha256"]:
            raise ValueError("Recorded bytes differ: " + relative)
        if source:
            blob = hashlib.sha1(f"blob {len(actual)}\0".encode() + actual).hexdigest()
            if blob != expected["git_blob"]:
                raise ValueError("Recorded Git blob differs: " + relative)
        if not source and relative.endswith(".md"):
            mapping = expected.get("origin_relative_links", {})
            if md_links(actual) != set(mapping):
                raise ValueError("Origin Markdown link map differs: " + relative)
            for target, link in mapping.items():
                original_path = valid_path(posixpath.normpath(posixpath.join(
                    posixpath.dirname(origin), target.split("#", 1)[0])))
                if (link["origin_path"] != original_path or
                        link["canonical_url"] != f"{ORIGIN}/blob/{commit}/{original_path}" or
                        not HEX40.fullmatch(link["git_object"])):
                    raise ValueError("Invalid origin Markdown link mapping: " + relative)
                links += 1
    return entries, links


def verify(root, mode="worktree", ref=None, baseline=BASELINE, protect_refs=()):
    current = Inventory(root, mode, ref)
    frozen = Inventory(root, "ref", baseline)
    if current.read(SOURCE) != frozen.read(SOURCE):
        raise ValueError("Historical source manifest changed")
    sources, _ = check_manifest(frozen, SOURCE, source=True)
    # The exact original source is checked in the immutable Git object. Active
    # source changes are expected and are separately identified by build receipts.
    manifests = current.manifests()
    if not frozen.manifests() or not set(frozen.manifests()).issubset(manifests):
        raise ValueError("Missing frozen evidence manifest")
    # Protect the initial archive and every previously merged evidence cohort.
    for old in [frozen, *(Inventory(root, "ref", r) for r in protect_refs)]:
        for manifest in old.manifests():
            if current.read(manifest) != old.read(manifest):
                raise ValueError("Previously recorded manifest changed: " + manifest)
            entries, _ = check_manifest(old, manifest)
            for path in entries:
                if current.read(path) != old.read(path):
                    raise ValueError("Previously recorded evidence changed: " + path)
    evidence = set()
    origin_links = 0
    for manifest in manifests:
        entries, links = check_manifest(current, manifest)
        overlap = evidence.intersection(entries)
        if overlap:
            raise ValueError("Evidence belongs to multiple cohorts: " + sorted(overlap)[0])
        evidence.update(entries)
        origin_links += links
    documents = {"README.md", "COPYING.md", "evidence/README.md"}
    documents.update(p for p in current.files if re.fullmatch(r"docs/[^/]+\.md", p))
    local_links = 0
    for document in sorted(documents):
        for target in md_links(current.read(document)):
            relative = valid_path(posixpath.normpath(posixpath.join(
                posixpath.dirname(document), target.split("#", 1)[0])))
            if relative not in current.files:
                raise ValueError("Broken local document link in " + document + ": " + target)
            local_links += 1
    return {
        "schema": "widac-record-verification/2", "status": "PASS",
        "baseline": baseline, "byte_source": ref or mode.upper(),
        "frozen_source_files_checked": len(sources),
        "evidence_files_checked": len(evidence),
        "files_checked": len(sources) + len(evidence),
        "provenance_manifests_checked": len(manifests) + 1,
        "local_document_links_checked": local_links,
        "origin_report_links_checked": origin_links,
        "scope": "Offline integrity of archived source and evidence; not active firmware or RF qualification"
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--git-ref")
    mode.add_argument("--index", action="store_true")
    parser.add_argument("--protect-ref", action="append", default=[],
                        help="Also require unchanged manifests/evidence from this previously published ref")
    args = parser.parse_args()
    try:
        result = verify(ROOT, "ref" if args.git_ref else "index" if args.index else "worktree",
                        args.git_ref, protect_refs=args.protect_ref)
    except (ValueError, KeyError, TypeError, OSError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"Record verification failed: {exc}\n")
    print(json.dumps(result, sort_keys=True))


if __name__ == "__main__":
    main()

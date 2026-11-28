#!/usr/bin/env python3
"""Record selected closed result tables without copying raw/image/private data."""
import argparse
import hashlib
import json
import pathlib
import posixpath
import re
import subprocess

FILES = (
    "SDR-PROOF.csv", "METAL-RX-SMOKE-WIFI-FINDINGS.csv",
    "METAL-RX-SMOKE-WIFI-FINDINGS-manifest.json", "METAL-RATE-WIFI-FINDINGS.csv",
    "METAL-RATE-WIFI-FINDINGS-manifest.json", "METAL-FRAMED-WIFI-FINDINGS.json",
    "METAL-FRAMED-WIFI-FINDINGS.csv", "METAL-FRAMED-WIFI-FINDINGS-manifest.json",
    "METAL-FRAMED-POSITION-COMPARISON.json", "METAL-FRAMED-POSITION-COMPARISON.csv",
    "METAL-FRAMED-POSITION-COMPARISON-windows.csv", "METAL-FRAMED-POSITION-COMPARISON-manifest.json",
    "metal-initial-archive-receipt.json", "sdr-archive-receipt.json")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-checkout", required=True, type=pathlib.Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--publication-revision")
    mode.add_argument("--unpublished-closed", action="store_true")
    parser.add_argument("--extra-file", action="append", default=[],
                        help="Explicit additional closed evidence JSON/CSV/Markdown basename; requires a publication commit")
    parser.add_argument("--extra-only", action="store_true",
                        help="Import only named additional files into a separate cohort manifest")
    parser.add_argument("--manifest-name", default="evidence-snapshot.json")
    args = parser.parse_args()
    root = pathlib.Path(__file__).resolve().parents[1]
    commit = None
    if args.publication_revision:
        commit = subprocess.check_output(["git", "-C", str(args.source_checkout), "rev-parse",
                                          "--verify", args.publication_revision + "^{commit}"]).decode().strip()
    if args.extra_file and not commit:
        raise ValueError("Follow-up evidence requires an immutable publication commit")
    if not re.fullmatch(r"[a-z0-9][a-z0-9_-]*evidence-snapshot\.json|evidence-snapshot\.json", args.manifest_name):
        raise ValueError("Choose a cohort evidence-snapshot JSON basename")
    if args.extra_only and (not args.extra_file or args.manifest_name == "evidence-snapshot.json"):
        raise ValueError("A separate cohort requires named files and its own manifest")
    for name in args.extra_file:
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*\.(?:json|csv|md)", name):
            raise ValueError("Additional evidence must be a JSON/CSV/Markdown basename")
    selected = tuple(dict.fromkeys((*(() if args.extra_only else FILES), *args.extra_file)))
    manifest = {"schema": "widac-evidence-snapshot/1",
                "origin_repository": "https://github.com/techrote/cyd-diviner",
                "publication_commit": commit,
                "publication_state": "PINNED_COMMIT" if commit else "CLOSED_FILES_PENDING_ORIGIN_PUBLICATION",
                "scope": "Exact selected closed analysis/receipt bytes; physical firmware origins remain inside original evidence",
                "files": {}}
    for name in selected:
        origin_path = "evidence/" + name
        data = (subprocess.check_output(["git", "-C", str(args.source_checkout), "show", f"{commit}:{origin_path}"])
                if commit else (args.source_checkout / origin_path).read_bytes())
        path = root / origin_path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        manifest["files"][origin_path] = {"origin_path": origin_path,
            "sha256": hashlib.sha256(data).hexdigest(), "bytes": len(data),
            "url": f"https://github.com/techrote/cyd-diviner/blob/{commit or 'codex/perf-characterisation-001'}/{origin_path}"}
        if commit and name.endswith(".md"):
            links = {}
            for target in re.findall(r"\]\(([^)]+)\)", data.decode("utf-8-sig")):
                if target.startswith(("https://", "http://", "#")):
                    continue
                linked_path = posixpath.normpath(posixpath.join("evidence", target.split("#", 1)[0]))
                if linked_path.startswith(("../", "/")):
                    raise ValueError("Origin report link escapes repository")
                blob = subprocess.check_output(["git", "-C", str(args.source_checkout), "rev-parse",
                                                "--verify", f"{commit}:{linked_path}"]).decode().strip()
                links[target] = {"origin_path": linked_path, "git_object": blob,
                    "canonical_url": f"https://github.com/techrote/cyd-diviner/blob/{commit}/{linked_path}"}
            manifest["files"][origin_path]["origin_relative_links"] = links
    (root / "provenance" / args.manifest_name).write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"files_copied": len(selected), "publication_commit": commit,
                      "publication_state": manifest["publication_state"]}))


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Record selected closed result tables without copying raw/image/private data."""
import argparse
import hashlib
import json
import pathlib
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
    args = parser.parse_args()
    root = pathlib.Path(__file__).resolve().parents[1]
    commit = None
    if args.publication_revision:
        commit = subprocess.check_output(["git", "-C", str(args.source_checkout), "rev-parse",
                                          "--verify", args.publication_revision + "^{commit}"]).decode().strip()
    manifest = {"schema": "widac-evidence-snapshot/1",
                "origin_repository": "https://github.com/techrote/cyd-diviner",
                "publication_commit": commit,
                "publication_state": "PINNED_COMMIT" if commit else "CLOSED_FILES_PENDING_ORIGIN_PUBLICATION",
                "scope": "Exact selected closed analysis/receipt bytes; physical firmware origins remain inside original evidence",
                "files": {}}
    for name in FILES:
        origin_path = "evidence/" + name
        data = (subprocess.check_output(["git", "-C", str(args.source_checkout), "show", f"{commit}:{origin_path}"])
                if commit else (args.source_checkout / origin_path).read_bytes())
        path = root / origin_path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        manifest["files"][origin_path] = {"origin_path": origin_path,
            "sha256": hashlib.sha256(data).hexdigest(), "bytes": len(data),
            "url": f"https://github.com/techrote/cyd-diviner/blob/{commit or 'codex/perf-characterisation-001'}/{origin_path}"}
    (root / "provenance/evidence-snapshot.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"files_copied": len(FILES), "publication_commit": commit,
                      "publication_state": manifest["publication_state"]}))


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Archive one paired WiDAC idle HID run with raw status logs and hashes."""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import tempfile
import zipfile
from pathlib import Path


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def write_json(path: Path, value: object) -> None:
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--run-dir", type=Path, required=True)
    args = parser.parse_args()
    run = args.run_dir.resolve()
    receipt_path = run / "paired-idle-receipt.json"
    receipt = json.loads(receipt_path.read_text(encoding="utf-8-sig"))
    if receipt.get("schema") != "widac-paired-idle-physical-receipt-v1":
        parser.error("input does not contain a paired idle physical receipt")

    names = [
        "paired-idle-receipt.json",
        "source-hid.jsonl",
        "sink-hid.jsonl",
        "source-summary.json",
        "sink-summary.json",
        "source.stderr.txt",
        "sink.stderr.txt",
    ]
    paths = [run / name for name in names if (run / name).is_file()]
    missing = sorted(set(names[:5]) - {path.name for path in paths})
    if missing:
        parser.error(f"missing required idle evidence files: {', '.join(missing)}")
    expected = {
        "source-hid.jsonl": receipt.get("sourceRawSha256"),
        "sink-hid.jsonl": receipt.get("sinkRawSha256"),
    }
    for name, digest in expected.items():
        if digest and sha256(run / name) != digest:
            raise ValueError(f"{name} does not match the hash in paired-idle-receipt.json")

    archive = run / "trial-evidence.zip"
    with tempfile.TemporaryDirectory(prefix="widac-idle-evidence-") as temp_dir:
        stage = Path(temp_dir)
        for path in paths:
            shutil.copy2(path, stage / path.name)
        manifest = {
            "schema": "widac-paired-idle-archive-manifest-v1",
            "evidenceId": run.name,
            "omittedMachineIdentifiers": True,
            "files": [
                {"name": path.name, "sizeBytes": path.stat().st_size,
                 "sha256": sha256(path)}
                for path in sorted(stage.iterdir())
            ],
        }
        write_json(stage / "archive-manifest.json", manifest)
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as bundle:
            for path in sorted(stage.iterdir()):
                bundle.write(path, arcname=path.name)

    archive_receipt = {
        "schema": "widac-paired-idle-archive-receipt-v1",
        "evidenceId": run.name,
        "archive": archive.name,
        "archiveSizeBytes": archive.stat().st_size,
        "archiveSha256": sha256(archive),
        "outcome": receipt.get("outcome"),
        "sourceFirmwareSha256": receipt.get("sourceFirmwareSha256"),
        "sinkFirmwareSha256": receipt.get("sinkFirmwareSha256"),
        "files": manifest["files"],
    }
    write_json(run / "archive-receipt.json", archive_receipt)
    print(json.dumps(archive_receipt, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

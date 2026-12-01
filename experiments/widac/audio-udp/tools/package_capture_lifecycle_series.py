#!/usr/bin/env python3
"""Create a compact, hash-addressed archive for a persistent-source capture series."""

from __future__ import annotations

import hashlib
import json
import tempfile
import zipfile
from pathlib import Path


ROOT_FILES = (
    "series-summary.json",
    "persistent-source-tone.wav",
    "source-generation.json",
    "persistent-source-playing.json",
    "persistent-source-player.stdout.json",
    "persistent-source-player.stderr.txt",
)
CYCLE_FILES = (
    "trial-receipt.json",
    "sink-capture.receipt.json",
    "sink-capture.wav",
    "tone-analysis.json",
    "tone-steady-analysis.json",
    "tone-after-20ms-analysis.json",
    "tone-after-100ms-analysis.json",
    "source-hid.jsonl",
    "sink-hid.jsonl",
    "source-hid.stdout.json",
    "sink-hid.stdout.json",
    "source-feature.jsonl",
    "sink-feature.jsonl",
    "source-feature.stdout.json",
    "sink-feature.stdout.json",
    "player.stdout.json",
    "capture.stdout.json",
    "capture.stderr.txt",
    "runner.stdout.txt",
    "runner.stderr.txt",
)


def sha256_file(path: Path, start: int = 0, length: int | None = None) -> str:
    digest = hashlib.sha256()
    remaining = length
    with path.open("rb") as stream:
        stream.seek(start)
        while remaining is None or remaining > 0:
            block = stream.read(1024 * 1024 if remaining is None else min(1024 * 1024, remaining))
            if not block:
                break
            digest.update(block)
            if remaining is not None:
                remaining -= len(block)
    if remaining not in (None, 0):
        raise ValueError(f"truncated file range: {path}")
    return digest.hexdigest()


def wav_data_range(path: Path) -> tuple[int, int]:
    with path.open("rb") as stream:
        header = stream.read(12)
        if len(header) != 12 or header[:4] != b"RIFF" or header[8:] != b"WAVE":
            raise ValueError(f"not a RIFF/WAVE file: {path}")
        while True:
            chunk_header = stream.read(8)
            if not chunk_header:
                break
            if len(chunk_header) != 8:
                raise ValueError(f"truncated WAVE chunk header: {path}")
            name, size = chunk_header[:4], int.from_bytes(chunk_header[4:], "little")
            start = stream.tell()
            if name == b"data":
                if start + size > path.stat().st_size:
                    raise ValueError(f"truncated WAVE data chunk: {path}")
                return start, size
            stream.seek(size + (size & 1), 1)
    raise ValueError(f"WAVE data chunk missing: {path}")


def verify_pcm_sidecar(wav_path: Path, raw_path: Path) -> None:
    start, size = wav_data_range(wav_path)
    if size != raw_path.stat().st_size:
        raise ValueError(f"WAVE/raw PCM lengths differ: {wav_path} vs {raw_path}")
    if sha256_file(wav_path, start, size) != sha256_file(raw_path):
        raise ValueError(f"WAVE data differs from raw PCM sidecar: {wav_path} vs {raw_path}")


def selected_files(run: Path, summary: dict) -> tuple[list[Path], list[str]]:
    files = []
    raw_omitted = []
    for name in ROOT_FILES:
        path = run / name
        if not path.is_file():
            raise FileNotFoundError(f"missing lifecycle-series file: {path}")
        files.append(path)

    source_wav = run / "persistent-source-tone.wav"
    source_raw = run / "persistent-source-tone.raw"
    if not source_raw.is_file():
        raise FileNotFoundError(f"missing persistent source PCM sidecar: {source_raw}")
    verify_pcm_sidecar(source_wav, source_raw)
    raw_omitted.append(source_raw.name)

    cycles = summary.get("trials", [])
    if len(cycles) != summary.get("cyclesCompleted") or not cycles:
        raise ValueError("series summary cycle count does not match its trial rows")
    for expected_cycle, trial in enumerate(cycles, 1):
        cycle = trial.get("cycle")
        directory_name = trial.get("evidenceDirectory")
        expected_name = f"capture-{expected_cycle:02d}"
        if cycle != expected_cycle or directory_name != expected_name:
            raise ValueError("series trial order or evidence directory is invalid")
        cycle_dir = run / expected_name
        for name in CYCLE_FILES:
            path = cycle_dir / name
            if name in {"trial-receipt.json", "sink-capture.receipt.json", "sink-capture.wav"} and not path.is_file():
                raise FileNotFoundError(f"missing required lifecycle cycle file: {path}")
            if path.is_file():
                files.append(path)
        raw_path = cycle_dir / "sink-capture.raw"
        if not raw_path.is_file():
            raise FileNotFoundError(f"missing capture PCM sidecar: {raw_path}")
        verify_pcm_sidecar(cycle_dir / "sink-capture.wav", raw_path)
        raw_omitted.append(f"{expected_name}/{raw_path.name}")
    return files, raw_omitted


def create_archive(run: Path) -> dict:
    summary = json.loads((run / "series-summary.json").read_text(encoding="utf-8-sig"))
    files, raw_omitted = selected_files(run, summary)
    if (run / "trial-evidence.zip").exists():
        raise FileExistsError(f"archive already exists: {run / 'trial-evidence.zip'}")

    manifest_files = [
        {
            "name": path.relative_to(run).as_posix(),
            "sizeBytes": path.stat().st_size,
            "sha256": sha256_file(path),
        }
        for path in sorted(files)
    ]
    manifest = {
        "schema": "widac-capture-lifecycle-archive-manifest-v1",
        "seriesDirectory": run.name,
        "seriesOutcome": summary.get("outcome"),
        "cyclesCompleted": summary.get("cyclesCompleted"),
        "omittedRedundantRawPcmFiles": raw_omitted,
        "pcmPreservation": "Each omitted raw sidecar was byte-hash compared with its corresponding RIFF/WAVE data chunk before packaging.",
        "files": manifest_files,
    }
    (run / "archive-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    archive = run / "trial-evidence.zip"
    with tempfile.TemporaryDirectory(prefix="widac-capture-series-") as temporary:
        stage = Path(temporary)
        for source in files:
            destination = stage / source.relative_to(run)
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(source.read_bytes())
        (stage / "archive-manifest.json").write_text(
            json.dumps(manifest, indent=2) + "\n", encoding="utf-8"
        )
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as bundle:
            for path in sorted(stage.rglob("*")):
                if path.is_file():
                    bundle.write(path, arcname=path.relative_to(stage).as_posix())

    receipt = {
        "schema": "widac-capture-lifecycle-archive-receipt-v1",
        "archive": archive.name,
        "archiveSizeBytes": archive.stat().st_size,
        "archiveSha256": sha256_file(archive),
        "seriesOutcome": summary.get("outcome"),
        "cyclesCompleted": summary.get("cyclesCompleted"),
        "sourceFirmwareSha256": summary.get("sourceFirmwareSha256"),
        "sinkFirmwareSha256": summary.get("sinkFirmwareSha256"),
        "manifest": "archive-manifest.json",
    }
    (run / "archive-receipt.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    return receipt


def main() -> int:
    import argparse

    parser = argparse.ArgumentParser()
    parser.add_argument("--run-dir", type=Path, required=True)
    args = parser.parse_args()
    result = create_archive(args.run_dir.resolve())
    print(json.dumps(result, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

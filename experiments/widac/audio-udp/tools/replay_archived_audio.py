#!/usr/bin/env python3
"""Read-only recovery of pre-existing WiDAC release assets and original audio.
No board, serial, audio, HID or RF device is opened. No GitHub object is changed.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import shutil
import subprocess
import tempfile
import zipfile
from pathlib import Path, PurePosixPath
from evaluate_recordings import pcm_wave, waveform_metrics, file_hash

REPOSITORY = "techrote/WiDAC-ESP32S3-SDR"
MAX_EXPANDED = 4 * 1024**3
MAX_MEMBERS = 5000

def save(path, report):
    path.write_text(json.dumps(report, indent=2, allow_nan=False) + "\n", encoding="utf-8")

def safe_member(name):
    p = PurePosixPath(name.replace("\\", "/"))
    if p.is_absolute() or ".." in p.parts or ":" in name or "\x00" in name:
        raise ValueError("Unsafe archive member")
    return p

def inspect_archive(path, entry, output, scratch, analyze):
    rows, waves = [], []
    with zipfile.ZipFile(path) as archive:
        members = archive.infolist()
        if len(members) > MAX_MEMBERS or sum(v.file_size for v in members) > MAX_EXPANDED:
            raise ValueError("Archive exceeds declared bounded scan")
        names = set()
        for member in members:
            name = safe_member(member.filename)
            if name.as_posix() in names:
                raise ValueError("Duplicate archive member")
            names.add(name.as_posix())
            if member.is_dir():
                continue
            h = hashlib.sha256()
            wave_path = scratch / "member.wav"
            is_wave = name.suffix.lower() == ".wav" and analyze
            dst = wave_path.open("wb") if is_wave else None
            try:
                with archive.open(member) as src:
                    for block in iter(lambda: src.read(1024 * 1024), b""):
                        h.update(block)
                        if dst:
                            dst.write(block)
            finally:
                if dst:
                    dst.close()
            row = {"path": name.as_posix(), "bytes": member.file_size, "sha256": h.hexdigest()}
            rows.append(row)
            if is_wave:
                result = dict(row)
                samples = None
                try:
                    samples = pcm_wave(wave_path)
                    result["waveform"] = waveform_metrics(samples)
                    compact = {k: result["waveform"][k] for k in (
                        "frames", "seconds", "leading_exact_zero_frames", "first_10ms_exactly_silent",
                        "exact_zero_frames", "longest_zero_run_frames", "largest_zero_runs_at_least_1ms")}
                    print("WIDAC_HISTORICAL_WAV " + json.dumps({"asset_id": entry["id"], "path": name.as_posix(), "sha256": h.hexdigest(), **compact}), flush=True)
                except ValueError as exc:
                    result["analysis_status"] = "UNSUPPORTED_OR_INVALID_WAV"
                    result["analysis_error"] = str(exc)
                finally:
                    if samples is not None:
                        samples._mmap.close()
                    wave_path.unlink(missing_ok=True)
                waves.append(result)
    return {"members": rows, "waveforms": waves, "zip_crc_verified": True}

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--index", default=str(Path(__file__).resolve().parents[4] / "evidence/widac-audio-udp/adaptive-wireless-audio-002/historical-assets.json"))
    parser.add_argument("--scope", choices=("critical", "lineage", "workflow", "available"), default="critical")
    parser.add_argument("--output", required=True)
    parser.add_argument("--retain-archives", action="store_true")
    parser.add_argument("--local-assets", type=Path, help="Read only exact named archived files from this folder; do not access GitHub")
    args = parser.parse_args()
    index = json.loads(Path(args.index).read_text(encoding="utf-8"))
    if index.get("repository") != REPOSITORY or index.get("schema") != "widac-historical-asset-index-v1":
        raise SystemExit("Wrong historical asset index")
    output = Path(args.output)
    output.mkdir(parents=True, exist_ok=False)
    assets = [a for a in index["assets"] if (args.scope == "lineage" or args.scope == "critical" and a["critical"] or args.scope == "workflow" and a.get("kind") == "workflow" or args.scope == "available" and a.get("kind") in ("workflow", "repository"))]
    report = {"schema": "widac-historical-byte-recovery-v1", "evidence_class": "ARCHIVED_PHYSICAL_BYTES_REANALYSED_OFFLINE",
              "physical_acceptance": "HOLD", "new_physical_execution": False, "scope": args.scope,
              "index_sha256": file_hash(args.index), "assets": [], "all_requested_bytes_verified": False,
              "interpretation": "Original full windows preserved. Exact waveform silence is not a packet-loss oracle. No historical acceptance decision is revised."}
    shutil.copy2(args.index, output / "asset-index.json")
    with tempfile.TemporaryDirectory(prefix="widac-historical-") as temp:
        scratch = Path(temp)
        for entry in assets:
            row = {"id": entry["id"], "name": entry["name"], "expected_sha256": entry["sha256"], "expected_bytes": entry["bytes"], "source_url": entry["url"]}
            archive_path = scratch / entry["name"]
            try:
                if (entry.get("kind") != "repository" and not isinstance(entry["id"], int)) or entry["bytes"] > 1024**3:
                    raise ValueError("Invalid bounded asset metadata")
                endpoint = (f"repos/{REPOSITORY}/actions/artifacts/{entry['id']}/zip" if entry.get("kind") == "workflow" else f"repos/{REPOSITORY}/releases/assets/{entry['id']}")
                if entry.get("kind") == "repository" and not args.local_assets:
                    source = Path(__file__).resolve().parents[4] / safe_member(entry["repository_path"])
                    shutil.copy2(source, archive_path)
                    row["read_method"] = "AUTHENTICATED_REPOSITORY_COPY"
                elif args.local_assets:
                    candidates = (args.local_assets / str(entry["id"]) / entry["name"], args.local_assets / entry["name"])
                    source = next((p for p in candidates if p.is_file()), None)
                    if source is None:
                        raise FileNotFoundError("Exact indexed archive is missing from --local-assets")
                    shutil.copy2(source, archive_path)
                    row["read_method"] = "LOCAL_NAMED_ARCHIVE"
                else:
                    with archive_path.open("wb") as stream:
                        request = subprocess.run(["gh", "api", endpoint,
                                                  "-H", ("Accept: application/vnd.github+json" if entry.get("kind") == "workflow" else "Accept: application/octet-stream")], stdout=stream,
                                                 stderr=subprocess.PIPE, timeout=300)
                    if request.returncode:
                        raise RuntimeError("Authorized asset read failed: " + request.stderr.decode("utf-8", "replace")[:500])
                    row["read_method"] = "AUTHORIZED_GITHUB_API"
                row["actual_bytes"] = archive_path.stat().st_size
                row["actual_sha256"] = file_hash(archive_path)
                if row["actual_bytes"] != entry["bytes"] or row["actual_sha256"] != entry["sha256"]:
                    raise ValueError("Release asset bytes differ from authenticated metadata")
                if archive_path.suffix.lower() == ".zip":
                    details = inspect_archive(archive_path, entry, output, scratch, entry["critical"])
                    for expected in entry.get("member_expectations", []):
                        matches = [r for r in details["members"] if r["path"] == expected["name"] or r["path"].endswith("/" + expected["name"])]
                        if len(matches) != 1 or matches[0]["sha256"] != expected["sha256"] or matches[0]["bytes"] != expected["sizeBytes"]:
                            raise ValueError("Historical member manifest mismatch: " + expected["name"])
                    details["original_member_manifest_verified"] = bool(entry.get("member_expectations"))
                    details_name = f"asset-{entry['id']}-members.json"
                    save(output / details_name, details)
                    row.update({"member_index": details_name, "members": len(details["members"]), "waveforms": len(details["waveforms"]), "zip_crc_verified": details["zip_crc_verified"]})
                if args.retain_archives:
                    destination = output / "original-assets" / str(entry["id"]) / entry["name"]
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(archive_path, destination)
                    row["retained_path"] = destination.relative_to(output).as_posix()
                row["status"] = "BYTE_VERIFIED"
            except (OSError, ValueError, RuntimeError, zipfile.BadZipFile, subprocess.TimeoutExpired) as exc:
                row.update(status="FAILED", error=str(exc))
            finally:
                archive_path.unlink(missing_ok=True)
            report["assets"].append(row)
            print("WIDAC_HISTORICAL_ASSET " + json.dumps(row, sort_keys=True), flush=True)
            save(output / "historical-recovery.json", report)
    report["all_requested_bytes_verified"] = len(report["assets"]) == len(assets) and all(a["status"] == "BYTE_VERIFIED" for a in report["assets"])
    save(output / "historical-recovery.json", report)
    print("WIDAC_HISTORICAL_SUMMARY " + json.dumps({k: v for k, v in report.items() if k != "assets"}), flush=True)
    return 0 if report["all_requested_bytes_verified"] else 1

if __name__ == "__main__":
    raise SystemExit(main())

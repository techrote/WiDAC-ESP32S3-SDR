#!/usr/bin/env python3
"""Package the R4 physical trial without duplicate raw/WAV payloads."""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import subprocess
import tempfile
import zipfile
from pathlib import Path


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def wav_data(path: Path) -> bytes:
    raw = path.read_bytes()
    if raw[:4] != b"RIFF" or raw[8:12] != b"WAVE":
        raise ValueError(f"not a RIFF/WAVE file: {path}")
    offset = 12
    while offset + 8 <= len(raw):
        name = raw[offset : offset + 4]
        size = int.from_bytes(raw[offset + 4 : offset + 8], "little")
        start = offset + 8
        if name == b"data":
            end = start + size
            if end > len(raw):
                raise ValueError(f"truncated WAVE data chunk: {path}")
            return raw[start:end]
        offset = start + size + (size & 1)
    raise ValueError(f"WAVE data chunk not found: {path}")


def read_json(path: Path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write_json(path: Path, value) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--repo", type=Path, required=True)
    parser.add_argument("--run-dir", type=Path, required=True)
    parser.add_argument("--image", type=Path, required=True)
    args = parser.parse_args()
    repo = args.repo.resolve()
    run = args.run_dir.resolve()
    image = args.image.resolve()
    if not repo.is_dir() or not run.is_dir() or not image.is_file():
        parser.error("repo, physical run and R4 image must exist")

    build = read_json(repo / "evidence/widac-audio-udp/builds/tx-r4.json")
    image_hash = sha256(image)
    if image_hash != build["image_sha256"] or image.stat().st_size != build["image_size_bytes"]:
        raise ValueError("R4 image does not match its pinned build receipt")

    physical = repo / "evidence/widac-audio-udp/physical"
    install_dir = physical / "r4-install-20261129"
    install = {
        "schema": "widac-physical-install-receipt-v1",
        "outcome": "PASS",
        "evidenceClass": "PHYSICAL-HARDWARE",
        "role": "tx",
        "boardLabel": "unmarked source",
        "boardMapping": (
            "User put the unmarked source into ROM mode; its UAC Audio control "
            "endpoints disappeared and COM22 USB Serial/JTAG appeared while "
            "Sharpie remained the sink. After application write, user tapped "
            "RESET without BOOT and the source UAC endpoints returned."
        ),
        "romPortObserved": "COM22",
        "chip": "ESP32-S3 revision 0.2",
        "flash": "4 MiB XMC",
        "psram": "2 MiB embedded PSRAM",
        "applicationOffset": "0x10000",
        "applicationImage": build["image"],
        "applicationImageSha256": image_hash,
        "applicationImageSizeBytes": image.stat().st_size,
        "sourceRevision": build["source_revision"],
        "idfRevision": build["idf_revision"],
        "idfVersion": build["idf_version"],
        "writeScope": "Application image only",
        "readbackVerification": "esptool reported hash of data verified",
        "bootloaderWritten": False,
        "partitionTableWritten": False,
        "efuseWritten": False,
        "chipIdentityAndPrivateFlashBackupPublished": False,
        "recovery": "User tapped RESET without BOOT; the UAC application endpoints returned.",
    }
    write_json(install_dir / "install-receipt.json", install)

    idle_dir = physical / "r4-idle-5s-20261129"
    idle_summaries = {}
    for role in ("source", "sink"):
        log_path = idle_dir / role / "hid.jsonl"
        records = [json.loads(line) for line in log_path.read_text(encoding="utf-8-sig").splitlines() if line]
        if len(records) < 2 or "summary" not in records[-1]:
            raise ValueError(f"incomplete {role} HID capture log")
        summary = records[-1]["summary"]
        if summary.get("outcome") != "PASS" or summary.get("statusSequenceGaps") != 0:
            raise ValueError(f"{role} HID idle capture did not pass")
        idle_summaries[role] = {
            **summary,
            "rawReportsPath": f"{role}/hid.jsonl",
            "rawReportsSizeBytes": log_path.stat().st_size,
            "rawReportsSha256": sha256(log_path),
        }
    source_delta = idle_summaries["source"]["counterDeltas"]
    sink_delta = idle_summaries["sink"]["counterDeltas"]
    idle_clean = (
        source_delta["txRingDropped"] == 0
        and source_delta["txSourceUnderflow"] == 0
        and source_delta["txSendErrors"] == 0
        and sink_delta["rxBadDatagrams"] == 0
        and sink_delta["rxMissingPackets"] == 0
        and sink_delta["rxUsbUnderflow"] == 0
        and sink_delta["rxRingDropped"] == 0
        and sink_delta["rxSequenceResyncs"] == 0
    )
    write_json(
        idle_dir / "paired-idle-receipt.json",
        {
            "schema": "widac-paired-idle-receipt-v1",
            "outcome": "PASS" if idle_clean else "FAIL",
            "evidenceClass": "PHYSICAL-HARDWARE",
            "durationSeconds": 5,
            "audioPlaybackActive": False,
            "audioCaptureActive": False,
            "sourceFirmwareSha256": image_hash,
            "source": idle_summaries["source"],
            "sink": idle_summaries["sink"],
            "interpretation": (
                "Both v2 HID channels were continuously serviced and the paired idle UDP "
                "counters had no new errors during the measured window. This is an idle "
                "preflight only and does not qualify audio transport."
            ),
        },
    )

    host_dll = repo / "experiments/widac/audio-udp/host/bin/Release/net8.0-windows/WiDACHost.dll"
    captured_wav = run / "sink-capture.wav"
    analysis_result = subprocess.run(
        ["dotnet", str(host_dll), "--analyze-tone", "--wav", str(captured_wav),
         "--frequency", "997", "--skip-seconds", "0.1"],
        check=False,
        capture_output=True,
        text=True,
    )
    if analysis_result.returncode != 0:
        raise RuntimeError(f"tone reanalysis failed: {analysis_result.stderr}")
    analysis = json.loads(analysis_result.stdout)
    if analysis["outcome"] != "PASS" or analysis["recordingSha256"] != sha256(captured_wav):
        raise ValueError("windowed analysis failed or refers to a different WAV")

    host_source = repo / "experiments/widac/audio-udp/host/Program.cs"
    offline_tests = repo / "experiments/widac/audio-udp/host/test_offline.ps1"
    revision = subprocess.run(
        ["git", "-C", str(repo), "rev-parse", "HEAD"],
        check=True,
        capture_output=True,
        text=True,
    ).stdout.strip()
    write_json(
        physical / "r4-duplex-10s-20261129/host-reanalysis.json",
        {
            "schema": "widac-physical-host-reanalysis-v1",
            "evidenceClass": "HOST-ANALYSIS",
            "outcome": "PASS",
            "originalTrialOutcome": "FAIL",
            "originalToneAnalyzerDisposition": "FAIL; preserved unchanged in archive",
            "correctedToneAnalyzerDisposition": "PASS",
            "analyzerMethod": (
                "Requested-tone energy is measured in independent 250 ms windows "
                "to tolerate slow sample-clock drift; the existing 20 ms RMS gap check remains."
            ),
            "reasonForReanalysis": (
                "The original whole-recording coherent Goertzel estimate cancelled tone "
                "energy as source and host sample clocks drifted in phase. Windowed analysis "
                "recovers the requested 997 Hz tone without changing the transport verdict."
            ),
            "recordingSha256": analysis["recordingSha256"],
            "toneRms": analysis["toneRms"],
            "totalRms": analysis["totalRms"],
            "toneToTotalRmsRatio": analysis["toneToTotalRmsRatio"],
            "medianToneWindowRms": analysis["medianToneWindowRms"],
            "minimumToneWindowRms": analysis["minimumToneWindowRms"],
            "attenuatedToneWindows": analysis["attenuatedToneWindows"],
            "attenuatedTwentyMillisecondWindows": analysis["attenuatedWindows"],
            "clippingSamples": analysis["clippingSamples"],
            "transportVerdictChanged": False,
            "analyzerSourceFileSha256": sha256(host_source),
            "offlineTestFileSha256": sha256(offline_tests),
            "sourceRevision": revision,
            "worktreeHadAnalyzerChanges": True,
        },
    )

    for wav_name, raw_name in (("source-tone.wav", "source-tone.raw"),
                               ("sink-capture.wav", "sink-capture.raw")):
        if wav_data(run / wav_name) != (run / raw_name).read_bytes():
            raise ValueError(f"WAVE data and raw PCM differ: {wav_name}")

    include = (
        "source-tone.wav",
        "sink-capture.wav",
        "source-generation.json",
        "source-playing.json",
        "sink-capture.receipt.json",
        "trial-receipt.json",
        "tone-analysis.json",
        "source-hid.jsonl",
        "sink-hid.jsonl",
    )
    with tempfile.TemporaryDirectory(prefix="widac-r4-evidence-") as temp_dir:
        stage = Path(temp_dir)
        for name in include:
            shutil.copy2(run / name, stage / name)
        corrected = stage / "tone-analysis-windowed-v1.json"
        corrected.write_text(json.dumps(analysis, indent=2) + "\n", encoding="utf-8")
        included_names = (*include, corrected.name)
        manifest = {
            "schema": "widac-physical-archive-manifest-v1",
            "evidenceId": "r4-duplex-10s-20261129",
            "description": "Original R4 run, original tone verdict and drift-tolerant reanalysis of the identical captured WAV.",
            "files": [
                {"name": name, "sizeBytes": (stage / name).stat().st_size,
                 "sha256": sha256(stage / name)}
                for name in included_names
            ],
            "omittedRedundantFiles": ["source-tone.raw", "sink-capture.raw"],
            "rawPcmPreservation": (
                "Each WAV data chunk was byte-compared with its raw PCM file before packaging; "
                "the duplicate standalone raw files are omitted."
            ),
            "omittedMachineIdentifiers": True,
        }
        write_json(stage / "archive-manifest.json", manifest)
        archive = physical / "r4-duplex-10s-20261129/r4-duplex-evidence.zip"
        archive.parent.mkdir(parents=True, exist_ok=True)
        with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED,
                             compresslevel=9) as bundle:
            for path in sorted(stage.iterdir()):
                bundle.write(path, arcname=path.name)

    trial = read_json(run / "trial-receipt.json")
    if trial.get("outcome") != "FAIL":
        raise ValueError("expected a preserved failing R4 physical verdict")
    write_json(
        archive.parent / "archive-receipt.json",
        {
            "schema": "widac-physical-archive-receipt-v1",
            "evidenceId": "r4-duplex-10s-20261129",
            "archive": archive.name,
            "archiveSizeBytes": archive.stat().st_size,
            "archiveSha256": sha256(archive),
            "files": manifest["files"],
            "originalTrialOutcome": trial["outcome"],
            "note": (
                "Tone reanalysis does not change the physical verdict: source ASRC underflow, "
                "sink missing/future packets, USB underflow, ring drops and a disabled sequence "
                "oracle remain failures or qualification limitations."
            ),
        },
    )
    print(json.dumps({"install": install, "archive": str(archive),
                      "archiveSha256": sha256(archive), "analysis": analysis}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Create a hash-addressed ZIP for one WiDAC Windows physical trial."""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import tempfile
import zipfile
from datetime import datetime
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
                raise ValueError(f"truncated WAVE data: {path}")
            return raw[start:end]
        offset = start + size + (size & 1)
    raise ValueError(f"WAVE data chunk missing: {path}")


def read_json(path: Path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write_json(path: Path, value) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def copy_unless_same_file(source: Path, destination: Path) -> None:
    if source.resolve() != destination.resolve():
        shutil.copy2(source, destination)


def trial_archive_file_names(run: Path, source_wav_name: str, sink_wav_name: str,
                             signal: str) -> list[str]:
    include = [
        source_wav_name,
        sink_wav_name,
        "source-generation.json",
        "source-playing.json",
        "sink-capture.receipt.json",
        "trial-receipt.json",
        "source-hid.jsonl",
        "sink-hid.jsonl",
        "source-hid.stdout.json",
        "sink-hid.stdout.json",
        "player.stdout.json",
        "capture.stdout.json",
    ]
    if signal == "sequence":
        include.extend(["trial-metadata-correction.json", "asrc-sequence-assessment.json"])
    else:
        include.extend(["tone-analysis.json", "tone-stream-assessment.json"])
    # Optional EP0 GET_FEATURE probes run concurrently with the stream. Keep
    # Source and Sink Wi-Fi state samples together so their trial-scoped MAC
    # pseudonyms can be correlated without retaining the random salt.
    include.extend(name for name in (
        "source-feature.jsonl", "source-feature.stdout.json", "source-feature.stderr.txt",
        "sink-feature.jsonl", "sink-feature.stdout.json", "sink-feature.stderr.txt",
    )
                   if (run / name).is_file())
    return include


def hid_counter_changes(path: Path, keys: list[str], stream_start: str, stream_stop: str) -> list[dict]:
    start = datetime.fromisoformat(stream_start.replace("Z", "+00:00"))
    stop = datetime.fromisoformat(stream_stop.replace("Z", "+00:00"))
    changes = []
    previous = None
    with path.open("r", encoding="utf-8-sig") as stream:
        for line in stream:
            current = json.loads(line)
            if "observedUtc" not in current:
                continue
            # HID capture logs now interleave timeout/recovery event rows with
            # reports. They have timestamps but no role/counter payload and
            # must not become a synthetic counter baseline.
            if "role" not in current:
                continue
            observed = datetime.fromisoformat(current["observedUtc"].replace("Z", "+00:00"))
            values = {key: current[key] for key in keys if key in current}
            if previous is not None:
                changed = {
                    key: {"before": previous["values"][key], "after": values[key]}
                    for key in values
                    if key in previous["values"] and values[key] != previous["values"][key]
                }
                if changed:
                    interval_start = previous["observed"]
                    interval_stop = observed
                    if interval_stop < start:
                        phase = "before_stream"
                    elif interval_start > stop:
                        phase = "after_stream"
                    elif interval_start >= start and interval_stop <= stop:
                        phase = "within_stream"
                    else:
                        phase = "boundary_interval_overlaps_stream_edge"
                    changes.append({
                        "previousReportUtc": interval_start.isoformat(),
                        "observationUtc": observed.isoformat(),
                        "observationIntervalMs": round((interval_stop - interval_start).total_seconds() * 1000, 3),
                        "phaseByReportInterval": phase,
                        "counterChanges": changed,
                    })
            previous = {"observed": observed, "values": values}
    return changes


def audio_underflow_changes(path: Path, stream_start: str, stream_stop: str) -> list[dict]:
    """Correlate report-6 underflow deltas with nearby report-5 ring snapshots."""
    start = datetime.fromisoformat(stream_start.replace("Z", "+00:00"))
    stop = datetime.fromisoformat(stream_stop.replace("Z", "+00:00"))
    startup_rows: list[dict] = []
    audio_rows: list[dict] = []
    with path.open("r", encoding="utf-8-sig") as stream:
        for line in stream:
            current = json.loads(line)
            observed_text = current.get("observedUtc")
            if not observed_text:
                continue
            if current.get("eventType") == "audio_startup_diagnostics_state":
                startup_rows.append(current)
            elif current.get("eventType") == "audio_diagnostics_state":
                audio_rows.append(current)

    changes = []
    previous = None
    for current in startup_rows:
        observed = datetime.fromisoformat(current["observedUtc"].replace("Z", "+00:00"))
        if previous is not None:
            before_events = int(previous.get("hardUnderflowEvents", 0))
            after_events = int(current.get("hardUnderflowEvents", 0))
            before_frames = int(previous.get("hardUnderflowFrames", 0))
            after_frames = int(current.get("hardUnderflowFrames", 0))
            event_delta = after_events - before_events
            frame_delta = after_frames - before_frames
            if event_delta > 0 or frame_delta > 0:
                interval_start = datetime.fromisoformat(previous["observedUtc"].replace("Z", "+00:00"))
                if observed < start:
                    phase = "before_stream"
                elif interval_start > stop:
                    phase = "after_stream"
                elif interval_start >= start and observed <= stop:
                    phase = "within_stream"
                else:
                    phase = "boundary_interval_overlaps_stream_edge"

                snapshot = None
                snapshot_delta_ms = None
                if audio_rows:
                    nearest = min(
                        audio_rows,
                        key=lambda row: abs((datetime.fromisoformat(
                            row["observedUtc"].replace("Z", "+00:00")
                        ) - observed).total_seconds()),
                    )
                    nearest_time = datetime.fromisoformat(nearest["observedUtc"].replace("Z", "+00:00"))
                    snapshot_delta_ms = round(abs((nearest_time - observed).total_seconds()) * 1000, 3)
                    snapshot = {
                        key: nearest.get(key)
                        for key in (
                            "observedUtc", "uptimeMs", "lastUnderflowUptimeMs",
                            "lastUnderflowReason", "lastUnderflowAvailableFrames",
                            "lastUnderflowCallbackFrames", "lastUnderflowMissingFrames",
                            "ringCurrentFrames", "jitterCurrentPackets",
                            "packetLastInterarrivalUs", "packetMaxInterarrivalUs",
                        )
                    }

                changes.append({
                    "phaseByReportInterval": phase,
                    "observationIntervalStartUtc": interval_start.isoformat(),
                    "observationUtc": observed.isoformat(),
                    "observationIntervalMs": round((observed - interval_start).total_seconds() * 1000, 3),
                    "elapsedFromStreamStartSecondsLowerBound": round((interval_start - start).total_seconds(), 3),
                    "elapsedFromStreamStartSecondsUpperBound": round((observed - start).total_seconds(), 3),
                    "counterChanges": {
                        "hardUnderflowEvents": {"before": before_events, "after": after_events, "delta": event_delta},
                        "hardUnderflowFrames": {"before": before_frames, "after": after_frames, "delta": frame_delta},
                    },
                    "lastHardUnderflowUptimeMs": current.get("lastHardUnderflowUptimeMs"),
                    "matchingAudioSnapshotDifferenceMs": snapshot_delta_ms,
                    "matchingAudioSnapshot": snapshot,
                    "interpretation": "Firmware report-counter change bounded by adjacent Feature-report samples; ring snapshot is nearest report 5, not an exact event-time measurement.",
                })
        previous = current
    return changes


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--repo", type=Path, required=True)
    parser.add_argument("--run-dir", type=Path, required=True)
    parser.add_argument("--evidence-id", required=True)
    parser.add_argument("--source-role", default="source")
    parser.add_argument("--sink-role", default="sink")
    parser.add_argument("--source-build", default="tx-r4.json",
                        help="source firmware build receipt filename under evidence/widac-audio-udp/builds")
    parser.add_argument("--sink-build", default="rx-r3.json",
                        help="sink firmware build receipt filename under evidence/widac-audio-udp/builds")
    args = parser.parse_args()
    repo = args.repo.resolve()
    run = args.run_dir.resolve()
    if not repo.is_dir() or not run.is_dir():
        parser.error("repo and physical run directory must exist")
    trial_path = run / "trial-receipt.json"
    trial = read_json(trial_path)
    signal = trial.get("signal", "tone")
    source_wav_name = f"source-{signal}.wav"
    source_raw_name = f"source-{signal}.raw"
    sink_wav_name = "sink-capture.wav"
    sink_raw_name = "sink-capture.raw"
    if wav_data(run / source_wav_name) != (run / source_raw_name).read_bytes():
        raise ValueError("source WAV data differs from its raw PCM file")
    sink_raw_available = (run / sink_raw_name).is_file()
    if sink_raw_available and wav_data(run / sink_wav_name) != (run / sink_raw_name).read_bytes():
        raise ValueError("capture WAV data differs from its raw PCM file")

    capture = read_json(run / "sink-capture.receipt.json")
    detailed_tone = read_json(run / "tone-analysis.json") if signal == "tone" else None
    build_dir = repo / "evidence/widac-audio-udp/builds"
    source_build = read_json(build_dir / args.source_build)
    sink_build = read_json(build_dir / args.sink_build)
    sequence = capture.get("sequenceOracle")
    source_window = trial.get("sourceHidCaptureWindow", {})
    sink_window = trial.get("sinkHidCaptureWindow", {})
    stream_start = capture.get("streamStartedUtc")
    stream_stop = capture.get("streamStoppedUtc")
    if not stream_start or not stream_stop:
        raise ValueError("capture receipt is missing stream boundary timestamps")
    if signal == "sequence":
        correction = {
            "schema": "widac-physical-trial-metadata-correction-v1",
            "evidenceId": args.evidence_id,
            "originalTrialReceiptPreserved": "trial-receipt.json",
            "corrections": [
                {
                    "field": "sourceTone",
                    "originalValue": trial.get("sourceTone"),
                    "correction": "This run used the PR28-compatible frame-index plus CRC sequence generator, not a 997 Hz tone.",
                },
                {
                    "field": "toneExitCode",
                    "originalValue": trial.get("toneExitCode"),
                    "correction": "The tone analyzer was not run for sequence mode; the runner left its default value in the receipt. It is not a tone-analysis result.",
                },
            ],
            "recordingDisposition": capture.get("recordingDisposition"),
            "hostStrictOutcome": capture.get("strictOutcome"),
            "hostStrictReasons": capture.get("strictOutcomeReasons"),
        }
        write_json(run / "trial-metadata-correction.json", correction)
        assessment_name = "asrc-sequence-assessment.json"
        assessment = {
            "schema": "widac-asrc-sequence-oracle-assessment-v1",
            "evidenceId": args.evidence_id,
            "outcome": "ORACLE-INAPPLICABLE-FAIL",
            "oracleResult": sequence,
            "interpretation": (
                "The PR28 frame-index plus CRC waveform requires each PCM frame codeword to survive exactly. "
                "This WiDAC path intentionally linearly interpolates in the source USB-to-UDP ASRC and again "
                "in the sink UDP-to-USB ASRC, so ordinary frame codewords and CRC bytes are changed even "
                "with continuous transport. The very low valid-frame count and huge inferred missing count "
                "are therefore not a defensible count of dropped audio samples. Keep the strict test FAIL; "
                "replace this oracle with an ASRC-aware pilot/correlation detector before using it for transport qualification."
            ),
            "hostWasapiContinuity": {
                "outcome": "PASS" if trial.get("hostContinuityClean") else "FAIL",
                "failures": trial.get("hostContinuityFailures", []),
                "devicePositionGapFrames": capture.get("devicePositionGapFrames"),
                "devicePositionOverlapFrames": capture.get("devicePositionOverlapFrames"),
            },
            "firmwareCountersDuringWASAPIStream": {
                "source": source_window,
                "sink": sink_window,
            },
            "observedFirmwareCounterChanges": {
                "source": hid_counter_changes(run / "source-hid.jsonl",
                    ["txRingDropped", "txSourceUnderflow", "txSendErrors"], stream_start, stream_stop),
                "sink": hid_counter_changes(run / "sink-hid.jsonl",
                    ["rxMissingPackets", "rxFuturePackets", "rxSequenceResyncs", "rxUsbUnderflow", "rxRingDropped"], stream_start, stream_stop),
            },
            "sinkAudioUnderflowEventTimeline": audio_underflow_changes(
                run / "sink-feature.jsonl", stream_start, stream_stop
            ) if (run / "sink-feature.jsonl").is_file() else [],
            "sourceFirmwareSha256": source_build["image_sha256"],
            "sinkFirmwareSha256": sink_build["image_sha256"],
            "usbAudioStreamStartUtc": stream_start,
            "usbAudioStreamStopUtc": stream_stop,
            "measurementLimitations": [
                "Counter changes are localized only to the interval between adjacent HID reports; observation time is not the exact event time.",
                "Counter window endpoints are bounded by adjacent 100 ms HID status reports; each boundary age is recorded in the trial receipt.",
                "HID counters are application-level observations, not proof that a packet reached the USB host.",
                "The ASRC-aware sample continuity oracle has not yet been implemented.",
            ],
        }
    elif signal == "tone":
        assessment_name = "tone-stream-assessment.json"
        host_continuity = trial.get("hostContinuityClean")
        assessment = {
            "schema": "widac-tone-stream-assessment-v1",
            "evidenceId": args.evidence_id,
            "trialOutcome": trial.get("outcome"),
            "toneAnalysis": trial.get("toneAnalysis"),
            "detailedToneAnalysis": detailed_tone,
            "hostWasapiContinuity": {
                "outcome": "PASS" if host_continuity is True else "FAIL" if host_continuity is False else "INCONCLUSIVE",
                "failures": trial.get("hostContinuityFailures", []),
                "devicePositionGapFrames": capture.get("devicePositionGapFrames"),
                "devicePositionOverlapFrames": capture.get("devicePositionOverlapFrames"),
                "measurement": trial.get("hostContinuityMeasurement"),
            },
            "firmwareCountersDuringWASAPIStream": {"source": source_window, "sink": sink_window},
            "observedFirmwareCounterChanges": {
                "source": hid_counter_changes(run / "source-hid.jsonl",
                    ["txRingDropped", "txSourceUnderflow", "txSendErrors"], stream_start, stream_stop),
                "sink": hid_counter_changes(run / "sink-hid.jsonl",
                    ["rxMissingPackets", "rxFuturePackets", "rxSequenceResyncs", "rxUsbUnderflow", "rxRingDropped"], stream_start, stream_stop),
            },
            "sourceFirmwareSha256": source_build["image_sha256"],
            "sinkFirmwareSha256": sink_build["image_sha256"],
            "usbAudioStreamStartUtc": stream_start,
            "usbAudioStreamStopUtc": stream_stop,
            "interpretation": "Preserve the trial's reported outcome. Tone analysis, shared/exclusive host continuity evidence, and firmware counters are reported independently. The tone analyzer's fixed 100 ms startup exclusion does not erase firmware counter results.",
            "measurementLimitations": [
                "Counter changes are localized only to the interval between adjacent HID reports; observation time is not the exact event time.",
                "Counter window endpoints are bounded by adjacent 100 ms HID status reports; each boundary age is recorded in the trial receipt.",
                "Tone presence and WASAPI position continuity do not prove exact PCM sample identity.",
                "Shared-mode NAudio captures do not expose WASAPI device-position or packet-discontinuity counters; their continuity disposition is INCONCLUSIVE unless measured by the direct-client path.",
            ],
        }
    else:
        raise ValueError(f"unsupported signal type: {signal}")
    write_json(run / assessment_name, assessment)

    include = trial_archive_file_names(run, source_wav_name, sink_wav_name, signal)
    if assessment_name not in include:
        include.append(assessment_name)
    files = [name for name in include if (run / name).is_file()]
    missing = sorted(set(include) - set(files))
    if missing:
        raise FileNotFoundError(f"missing evidence files: {', '.join(missing)}")
    evidence_dir = repo / "evidence/widac-audio-udp/physical" / args.evidence_id
    archive = evidence_dir / "trial-evidence.zip"
    with tempfile.TemporaryDirectory(prefix="widac-physical-trial-") as temp_dir:
        stage = Path(temp_dir)
        for name in files:
            shutil.copy2(run / name, stage / name)
        manifest = {
            "schema": "widac-physical-archive-manifest-v1",
            "evidenceId": args.evidence_id,
            "signal": signal,
            "omittedMachineIdentifiers": True,
            "omittedRedundantFiles": [source_raw_name, sink_raw_name],
            "rawPcmPreservation": (
                "Both WAV data chunks were byte-compared with their raw PCM files before packaging."
                if sink_raw_available else
                "The source WAV data chunk was byte-compared with its raw PCM sidecar. The NAudio shared-mode capture produced no separate raw sidecar; the captured WAVE is retained as the only sample container."
            ),
            "files": [
                {"name": name, "sizeBytes": (stage / name).stat().st_size,
                 "sha256": sha256(stage / name)}
                for name in files
            ],
        }
        write_json(stage / "archive-manifest.json", manifest)
        evidence_dir.mkdir(parents=True, exist_ok=True)
        copy_unless_same_file(run / assessment_name, evidence_dir / assessment_name)
        if signal == "sequence":
            copy_unless_same_file(
                run / "trial-metadata-correction.json",
                evidence_dir / "trial-metadata-correction.json",
            )
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as bundle:
            for path in sorted(stage.iterdir()):
                bundle.write(path, arcname=path.name)

    write_json(
        evidence_dir / "archive-receipt.json",
        {
            "schema": "widac-physical-archive-receipt-v1",
            "evidenceId": args.evidence_id,
            "archive": archive.name,
            "archiveSizeBytes": archive.stat().st_size,
            "archiveSha256": sha256(archive),
            "sourceFirmwareSha256": source_build["image_sha256"],
            "sinkFirmwareSha256": sink_build["image_sha256"],
            "trialOutcome": trial.get("outcome"),
            "signalAssessment": assessment.get("outcome", assessment.get("trialOutcome")),
            "files": manifest["files"],
        },
    )
    print(json.dumps({"archive": str(archive), "sha256": sha256(archive),
                      "signalAssessment": assessment.get("outcome", assessment.get("trialOutcome")),
                      "sourceWindow": source_window.get("counterDeltas"),
                      "sinkWindow": sink_window.get("counterDeltas")}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

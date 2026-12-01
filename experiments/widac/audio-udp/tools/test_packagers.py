from __future__ import annotations

import hashlib
import json
import subprocess
import struct
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from package_physical_trial import (  # noqa: E402
    audio_underflow_changes,
    copy_unless_same_file,
    hid_counter_changes,
    trial_archive_file_names,
)
from package_capture_lifecycle_series import create_archive  # noqa: E402


class PhysicalEvidencePackagingTests(unittest.TestCase):
    def test_capture_lifecycle_archive_verifies_and_omits_redundant_pcm(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            run = Path(temporary) / "series"
            cycle = run / "capture-01"
            cycle.mkdir(parents=True)
            pcm = struct.pack("<hh", 100, -100)

            def write_wav(path: Path, data: bytes) -> None:
                fmt = struct.pack("<HHIIHH", 1, 2, 48000, 192000, 4, 16)
                body = b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt
                body += b"data" + struct.pack("<I", len(data)) + data
                path.write_bytes(b"RIFF" + struct.pack("<I", len(body)) + body)

            for name, content in (
                ("persistent-source-tone.raw", pcm),
                ("source-generation.json", b"{}\n"),
                ("persistent-source-playing.json", b"{}\n"),
                ("persistent-source-player.stdout.json", b"{}\n"),
                ("persistent-source-player.stderr.txt", b""),
            ):
                (run / name).write_bytes(content)
            write_wav(run / "persistent-source-tone.wav", pcm)
            (run / "series-summary.json").write_text(json.dumps({
                "schema": "widac-persistent-source-capture-lifecycle-v1",
                "outcome": "PASS",
                "cyclesCompleted": 1,
                "sourceFirmwareSha256": "a" * 64,
                "sinkFirmwareSha256": "b" * 64,
                "trials": [{"cycle": 1, "evidenceDirectory": "capture-01"}],
            }), encoding="utf-8")
            for name, content in (
                ("trial-receipt.json", b"{}\n"),
                ("sink-capture.receipt.json", b"{}\n"),
                ("sink-capture.raw", pcm),
            ):
                (cycle / name).write_bytes(content)
            write_wav(cycle / "sink-capture.wav", pcm)

            receipt = create_archive(run)

            self.assertEqual(receipt["cyclesCompleted"], 1)
            with zipfile.ZipFile(run / "trial-evidence.zip") as archive:
                names = set(archive.namelist())
                self.assertIn("capture-01/sink-capture.wav", names)
                self.assertIn("persistent-source-tone.wav", names)
                self.assertIn("archive-manifest.json", names)
                self.assertNotIn("capture-01/sink-capture.raw", names)
                self.assertNotIn("persistent-source-tone.raw", names)

    def test_underflow_event_is_bounded_and_correlated_with_audio_snapshot(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            log = Path(temporary) / "sink-feature.jsonl"
            rows = [
                {
                    "eventType": "audio_startup_diagnostics_state",
                    "observedUtc": "2026-12-01T01:00:01.000Z",
                    "hardUnderflowEvents": 0,
                    "hardUnderflowFrames": 0,
                    "lastHardUnderflowUptimeMs": 0,
                },
                {
                    "eventType": "audio_diagnostics_state",
                    "observedUtc": "2026-12-01T01:00:01.490Z",
                    "uptimeMs": 1001490,
                    "lastUnderflowUptimeMs": 1001490,
                    "lastUnderflowReason": "ring-underflow",
                    "lastUnderflowAvailableFrames": 240,
                    "lastUnderflowCallbackFrames": 480,
                    "lastUnderflowMissingFrames": 240,
                    "ringCurrentFrames": 496,
                    "jitterCurrentPackets": 8,
                    "packetLastInterarrivalUs": 5167,
                    "packetMaxInterarrivalUs": 9000,
                },
                {
                    "eventType": "audio_startup_diagnostics_state",
                    "observedUtc": "2026-12-01T01:00:01.500Z",
                    "hardUnderflowEvents": 1,
                    "hardUnderflowFrames": 240,
                    "lastHardUnderflowUptimeMs": 1001490,
                },
            ]
            log.write_text("\n".join(json.dumps(row) for row in rows) + "\n", encoding="utf-8")

            events = audio_underflow_changes(
                log,
                "2026-12-01T01:00:00.000Z",
                "2026-12-01T01:01:00.000Z",
            )

            self.assertEqual(len(events), 1)
            event = events[0]
            self.assertEqual(event["phaseByReportInterval"], "within_stream")
            self.assertEqual(event["counterChanges"]["hardUnderflowFrames"]["delta"], 240)
            self.assertEqual(event["elapsedFromStreamStartSecondsLowerBound"], 1.0)
            self.assertEqual(event["elapsedFromStreamStartSecondsUpperBound"], 1.5)
            snapshot = event["matchingAudioSnapshot"]
            self.assertEqual(snapshot["lastUnderflowReason"], "ring-underflow")
            self.assertEqual(snapshot["lastUnderflowAvailableFrames"], 240)
            self.assertEqual(snapshot["ringCurrentFrames"], 496)
            self.assertEqual(snapshot["jitterCurrentPackets"], 8)

    def test_trial_archive_includes_optional_hid_feature_probe(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            run = Path(temporary)
            files = trial_archive_file_names(
                run, "source-tone.wav", "sink-capture.wav", "tone"
            )
            self.assertNotIn("source-feature.jsonl", files)
            self.assertNotIn("source-feature.stdout.json", files)
            self.assertNotIn("source-feature.stderr.txt", files)
            self.assertNotIn("sink-feature.jsonl", files)
            self.assertNotIn("sink-feature.stdout.json", files)
            self.assertNotIn("sink-feature.stderr.txt", files)
            (run / "source-feature.jsonl").write_text("{}\n", encoding="utf-8")
            (run / "source-feature.stdout.json").write_text("{}\n", encoding="utf-8")
            (run / "source-feature.stderr.txt").write_text("{}\n", encoding="utf-8")
            (run / "sink-feature.jsonl").write_text("{}\n", encoding="utf-8")
            (run / "sink-feature.stdout.json").write_text("{}\n", encoding="utf-8")
            (run / "sink-feature.stderr.txt").write_text("{}\n", encoding="utf-8")
            files = trial_archive_file_names(
                run, "source-tone.wav", "sink-capture.wav", "tone"
            )
            self.assertIn("source-feature.jsonl", files)
            self.assertIn("source-feature.stdout.json", files)
            self.assertIn("source-feature.stderr.txt", files)
            self.assertIn("sink-feature.jsonl", files)
            self.assertIn("sink-feature.stdout.json", files)
            self.assertIn("sink-feature.stderr.txt", files)

    def test_hid_timeout_events_do_not_break_counter_change_localisation(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            log = Path(temporary) / "sink-hid.jsonl"
            log.write_text(
                "\n".join([
                    json.dumps({
                        "observedUtc": "2026-11-30T00:00:00.000Z",
                        "elapsedSeconds": 0.0,
                        "reportSequence": 1,
                        "role": "sink",
                        "rxUsbUnderflow": 0,
                    }),
                    json.dumps({
                        "eventType": "read_timeout",
                        "observedUtc": "2026-11-30T00:00:00.500Z",
                        "elapsedSeconds": 0.5,
                        "consecutiveTimeouts": 1,
                    }),
                    json.dumps({
                        "observedUtc": "2026-11-30T00:00:01.000Z",
                        "elapsedSeconds": 1.0,
                        "reportSequence": 2,
                        "role": "sink",
                        "rxUsbUnderflow": 480,
                    }),
                ]) + "\n",
                encoding="utf-8",
            )

            changes = hid_counter_changes(
                log,
                ["rxUsbUnderflow"],
                "2026-11-30T00:00:00Z",
                "2026-11-30T00:00:02Z",
            )

            self.assertEqual(len(changes), 1)
            self.assertEqual(changes[0]["phaseByReportInterval"], "within_stream")
            self.assertEqual(changes[0]["observationIntervalMs"], 1000.0)
            self.assertEqual(
                changes[0]["counterChanges"]["rxUsbUnderflow"],
                {"before": 0, "after": 480},
            )

    def test_copy_unless_same_file_is_safe_and_still_copies(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source = root / "source.json"
            source.write_text("evidence\n", encoding="utf-8")

            copy_unless_same_file(source, source)
            self.assertEqual(source.read_text(encoding="utf-8"), "evidence\n")

            destination = root / "archive" / "source.json"
            destination.parent.mkdir()
            copy_unless_same_file(source, destination)
            self.assertEqual(destination.read_bytes(), source.read_bytes())

    def test_idle_archive_checks_raw_hashes_and_contains_receipt(self) -> None:
        script = Path(__file__).with_name("package_idle_pair.py")
        with tempfile.TemporaryDirectory() as temporary:
            run = Path(temporary) / "idle-run"
            run.mkdir()
            source = b'{"observedUtc":"2026-11-29T00:00:00Z","sequence":1}\n'
            sink = b'{"observedUtc":"2026-11-29T00:00:00Z","sequence":1}\n'
            (run / "source-hid.jsonl").write_bytes(source)
            (run / "sink-hid.jsonl").write_bytes(sink)
            (run / "source-summary.json").write_text("{}\n", encoding="utf-8")
            (run / "sink-summary.json").write_text("{}\n", encoding="utf-8")
            (run / "paired-idle-receipt.json").write_text(
                json.dumps({
                    "schema": "widac-paired-idle-physical-receipt-v1",
                    "outcome": "PASS",
                    "sourceRawSha256": hashlib.sha256(source).hexdigest(),
                    "sinkRawSha256": hashlib.sha256(sink).hexdigest(),
                }),
                encoding="utf-8",
            )

            result = subprocess.run(
                [sys.executable, str(script), "--run-dir", str(run)],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            archive_receipt = json.loads((run / "archive-receipt.json").read_text())
            self.assertEqual(archive_receipt["outcome"], "PASS")
            with zipfile.ZipFile(run / "trial-evidence.zip") as archive:
                names = set(archive.namelist())
                self.assertIn("paired-idle-receipt.json", names)
                self.assertIn("source-hid.jsonl", names)
                self.assertIn("sink-hid.jsonl", names)
                self.assertIn("archive-manifest.json", names)

    def test_idle_archive_rejects_corrupt_raw_hash(self) -> None:
        script = Path(__file__).with_name("package_idle_pair.py")
        with tempfile.TemporaryDirectory() as temporary:
            run = Path(temporary) / "idle-run"
            run.mkdir()
            for name in (
                "source-hid.jsonl",
                "sink-hid.jsonl",
                "source-summary.json",
                "sink-summary.json",
            ):
                (run / name).write_text("{}\n", encoding="utf-8")
            (run / "paired-idle-receipt.json").write_text(
                json.dumps({
                    "schema": "widac-paired-idle-physical-receipt-v1",
                    "sourceRawSha256": "0" * 64,
                    "sinkRawSha256": "0" * 64,
                }),
                encoding="utf-8",
            )
            result = subprocess.run(
                [sys.executable, str(script), "--run-dir", str(run)],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("does not match", result.stderr)


if __name__ == "__main__":
    unittest.main()

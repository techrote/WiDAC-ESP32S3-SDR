"""Offline matched-rate plan fixtures; no serial devices or RF access."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest
from unittest import mock

import sdr_metal_matched_pair as matched


def fixture_metadata(frames=32, seed=23063, stream_id=1):
    return {
        "schema": "greenfield_sdr_emit/1",
        "evidence_class": "GENERATED_STIMULUS",
        "symbol_bit_order": "MSB_first_per_byte",
        "source_rate_hz": 48000,
        "channels": 4,
        "oversample": 16,
        "payload_bits": 256,
        "baud_requested": 4416000,
        "baud_required_for_source_rate": 4416000,
        "frame_count": frames,
        "frame_symbols": 368,
        "symbols_total": frames * 368,
        "packed_bytes": frames * 46,
        "pcm_frames": frames * 4,
        "pcm_bytes": frames * 32,
        "seed": seed,
        "stream_id": stream_id,
        "source_frequency0_hz": 30,
        "no_RF_measurement": True,
        "payload_crc_present": False,
    }


def fixture_hashes():
    return {
        "stimulus/stream-symbols.bits": "a" * 64,
        "stimulus/stream-reference.pcm": "b" * 64,
        "stimulus/stream-boxcar.pcm": "c" * 64,
    }


class MatchedPairTests(unittest.TestCase):
    def test_twenty_pairs_are_balanced_and_reverse_the_first_rate(self):
        plan = matched.make_plan(fixture_metadata(), fixture_hashes(), 20)
        cases = plan["workloads"]
        self.assertEqual(len(cases), 40)
        self.assertEqual([c["baud"] for c in cases[:8]], [4416000, 8832000, 8832000, 4416000] * 2)
        first_rates = [cases[i]["baud"] for i in range(0, len(cases), 2)]
        self.assertEqual(first_rates.count(4416000), 10)
        self.assertEqual(first_rates.count(8832000), 10)
        self.assertEqual([c["matched_pair_position"] for c in cases[:4]], [0, 1, 0, 1])

    def test_each_pair_uses_the_same_source_and_only_baud_changes(self):
        plan = matched.make_plan(fixture_metadata(), fixture_hashes(), 2)
        for first, second in zip(plan["workloads"][::2], plan["workloads"][1::2]):
            self.assertEqual(first["generated_bits_sha256"], second["generated_bits_sha256"])
            self.assertEqual(first["bits_file"], second["bits_file"])
            self.assertEqual(first["stimulus"], second["stimulus"])
            self.assertEqual(first["reference_pcm_sha256"], second["reference_pcm_sha256"])
            self.assertEqual(first["boxcar_pcm_sha256"], second["boxcar_pcm_sha256"])
            differing = {key for key in first if first[key] != second[key]}
            self.assertEqual(differing, {"name", "matched_pair_position", "baud"})

    def test_validator_rejects_unbalanced_pair_order_or_mutated_shared_hash(self):
        plan = matched.make_plan(fixture_metadata(), fixture_hashes(), 2)
        reversed_plan = json.loads(json.dumps(plan))
        reversed_plan["workloads"][1]["baud"] = 4416000
        with self.assertRaisesRegex(ValueError, "baud order"):
            matched.validate_plan(reversed_plan)
        changed_hash = json.loads(json.dumps(plan))
        changed_hash["workloads"][1]["generated_bits_sha256"] = "d" * 64
        with self.assertRaisesRegex(ValueError, "source hash"):
            matched.validate_plan(changed_hash)

    def test_builder_emits_valid_bundle_and_validator_detects_file_changes(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            core = root / "core"; core.write_bytes(b"pinned offline core fixture")
            output = root / "bundle"
            metadata = fixture_metadata(frames=32)

            def fake_invoke(_core, _wsl, command_args, folder):
                prefix = Path(command_args[1])
                (Path(str(prefix) + "-symbols.bits")).write_bytes(b"s" * metadata["packed_bytes"])
                (Path(str(prefix) + "-reference.pcm")).write_bytes(b"r" * metadata["pcm_bytes"])
                (Path(str(prefix) + "-boxcar.pcm")).write_bytes(b"x" * metadata["pcm_bytes"])
                return 0, metadata, ["fixture-core", *command_args]

            with mock.patch.object(matched, "invoke_core", side_effect=fake_invoke):
                receipt = matched.build_bundle(output, core, 2, 32, 23063, 1,
                    expected_core_sha256=hashlib.sha256(core.read_bytes()).hexdigest())
            self.assertEqual(receipt["exposure_count"], 4)
            self.assertEqual(matched.validate_bundle(output)["status"], "PASS")
            source = output / "stimulus/stream-symbols.bits"
            source.write_bytes(b"t" * source.stat().st_size)
            with self.assertRaisesRegex(ValueError, "absent or changed"):
                matched.validate_bundle(output)

    def test_invalid_generator_metadata_and_pair_count_rejected(self):
        bad = fixture_metadata(); bad["channels"] = 2
        with self.assertRaisesRegex(ValueError, "channels"):
            matched.make_plan(bad, fixture_hashes(), 1)
        wrong_legacy_key = fixture_metadata()
        del wrong_legacy_key["baud_required_for_source_rate"]
        wrong_legacy_key["baud_required_for_source"] = 4416000
        with self.assertRaisesRegex(ValueError, "baud_required_for_source_rate"):
            matched.make_plan(wrong_legacy_key, fixture_hashes(), 1)
        for count in (0, 21, True):
            with self.subTest(count=count), self.assertRaises(ValueError):
                matched.make_plan(fixture_metadata(), fixture_hashes(), count)


if __name__ == "__main__":
    unittest.main()

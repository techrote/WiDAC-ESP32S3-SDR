#!/usr/bin/env python3
"""Build/validate a paired 4.416/8.832 Mbaud finite SDR-metal plan; no RF access."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import sys

from sdr_analyze import invoke as invoke_core
from sdr_capture import digest
from sdr_metal_capture import validate_plan as validate_capture_plan


BAUD_LOW = 4_416_000
BAUD_HIGH = 8_832_000
PAIR_BAUDS = (BAUD_LOW, BAUD_HIGH)
SOURCE = {
    "source_rate_hz": 48_000,
    "channels": 4,
    "oversample": 16,
    "payload_bits": 256,
    "baud_required_for_source_rate": BAUD_LOW,
    "frame_symbols": 368,
}
DEFAULT_FRAMES = 32
DEFAULT_SEED = 23_063
DEFAULT_STREAM_ID = 1
RX = {"init_path": "phy", "frequency_mhz": 2433, "offset_khz": -80, "manual_gain_index": 40}
TX = {"init_path": "phy", "trace_stride": 0, "trace_capacity": 0}
CASE_COMMON = {
    "rx_mode": "capture",
    "rate_hz": 80_000_000,
    "samples": 16_380,
    "rx_repeats": 1,
    "arm_delay_us": 500_000,
    "gap_us": 0,
    "timeout_us": 20_000,
    "tx_enabled": True,
    "tx_mode": "fast",
    "backoff0_quarter_db": 96,
    "backoff1_quarter_db": 112,
    "duration_us": 1_000_000,
    "mask_segment_us": 0,
    "pattern": "framed-pdm",
}


def _sha_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _repository_root() -> Path:
    return Path(__file__).resolve().parents[2]


def pinned_core_sha256() -> str:
    manifest = json.loads((_repository_root() / "experiments/sdr/protocol-manifest-metal.json").read_text(encoding="utf-8"))
    value = manifest.get("host_executable_sha256")
    if not isinstance(value, str) or len(value) != 64:
        raise ValueError("Pinned metal host-core hash is absent from protocol-manifest-metal.json")
    return value


def _check_metadata(metadata: dict, frames: int, seed: int, stream_id: int) -> None:
    expected = {**SOURCE, "frame_count": frames, "seed": seed, "stream_id": stream_id,
        "schema": "greenfield_sdr_emit/1", "evidence_class": "GENERATED_STIMULUS",
        "symbol_bit_order": "MSB_first_per_byte", "no_RF_measurement": True,
        "payload_crc_present": False, "baud_requested": BAUD_LOW}
    for key, value in expected.items():
        if metadata.get(key) != value:
            raise ValueError(f"Generated stream metadata {key!r} differs: expected {value!r}, got {metadata.get(key)!r}")
    symbols = frames * SOURCE["frame_symbols"]
    pcm_bytes = frames * SOURCE["payload_bits"] // SOURCE["oversample"] * 2
    if metadata.get("symbols_total") != symbols or metadata.get("packed_bytes") != symbols // 8:
        raise ValueError("Generated framed-symbol count or packed-byte count differs")
    if symbols % 8 or metadata.get("pcm_bytes") != pcm_bytes:
        raise ValueError("Generated stream byte alignment or PCM reference size differs")


def _make_cases(metadata: dict, files: dict[str, str], pairs: int) -> list[dict]:
    bit_path = "stimulus/stream-symbols.bits"
    reference_path = "stimulus/stream-reference.pcm"
    boxcar_path = "stimulus/stream-boxcar.pcm"
    cases = []
    for pair_index in range(pairs):
        pair_id = f"pair-{pair_index + 1:02d}"
        order = PAIR_BAUDS if pair_index % 2 == 0 else tuple(reversed(PAIR_BAUDS))
        for position, baud in enumerate(order):
            name = f"{pair_id}-{baud // 1000}k"
            cases.append({
                **CASE_COMMON,
                "name": name,
                "matched_pair_id": pair_id,
                "matched_pair_position": position,
                "baud": baud,
                "bit_count": metadata["symbols_total"],
                "bits_file": bit_path,
                "generated_bits_sha256": files[bit_path],
                "stimulus": metadata,
                "reference_pcm_file": reference_path,
                "reference_pcm_sha256": files[reference_path],
                "boxcar_pcm_file": boxcar_path,
                "boxcar_pcm_sha256": files[boxcar_path],
            })
    return cases


def make_plan(metadata: dict, files: dict[str, str], pairs: int = 20) -> dict:
    """Return the reproducible capture plan for one generated bitstream."""
    if type(pairs) is not int or not 1 <= pairs <= 20:
        raise ValueError("Matched pair count must be an integer from 1 to 20")
    _check_metadata(metadata, metadata.get("frame_count", -1), metadata.get("seed", -1), metadata.get("stream_id", -1))
    required_paths = {"stimulus/stream-symbols.bits", "stimulus/stream-reference.pcm", "stimulus/stream-boxcar.pcm"}
    if set(files) != required_paths or any(not isinstance(files[name], str) or len(files[name]) != 64 for name in required_paths):
        raise ValueError("Expected SHA-256 identities for the shared symbol, PCM and boxcar files")
    plan = {
        "schema": "cyd-sdr-metal-plan/1",
        "repetitions": 1,
        "receiver": dict(RX),
        "transmitter": {**TX, "symbol_capacity": metadata["symbols_total"]},
        "temperature_queries": True,
        "rf_overlap_scope": "One finite TX burst per RX aperture; clocks are independent and IQ must establish signal presence/overlap.",
        "matched_experiment": {
            "schema": "cyd-sdr-metal-matched-pair/1",
            "pair_count": pairs,
            "order_policy": "alternate the first baud by pair; each pair contains one exposure at each baud",
            "shared_source_sha256": files["stimulus/stream-symbols.bits"],
            "comparison_scope": "same 48kHz/4ch/OSR16/P256 source ring, transmitted at the required 4.416Mbaud and at 2x baud; raw framed-link comparison, not equal-audio-rate operation",
        },
        "workloads": _make_cases(metadata, files, pairs),
    }
    validate_plan(plan)
    return plan


def validate_plan(plan: dict) -> None:
    """Validate both ordinary harness constraints and matched-pair invariants."""
    validate_capture_plan(plan)
    if plan.get("repetitions") != 1 or plan.get("receiver") != RX or plan.get("temperature_queries") is not True:
        raise ValueError("Matched plan requires explicit one-entry-per-exposure ordering and the fixed RX setup")
    tx = plan.get("transmitter", {})
    if tx.get("init_path") != "phy" or tx.get("trace_stride") != 0 or tx.get("trace_capacity") != 0:
        raise ValueError("Matched plan requires direct-PHY fast TX with tracing disabled")
    matched = plan.get("matched_experiment", {})
    pairs = matched.get("pair_count")
    cases = plan.get("workloads", [])
    if type(pairs) is not int or not 1 <= pairs <= 20 or len(cases) != pairs * 2:
        raise ValueError("Each matched pair must contain exactly two explicit exposures")
    if matched.get("schema") != "cyd-sdr-metal-matched-pair/1":
        raise ValueError("Matched experiment schema is missing")
    if matched.get("order_policy") != "alternate the first baud by pair; each pair contains one exposure at each baud":
        raise ValueError("Unexpected baud-order policy")

    metadata = cases[0].get("stimulus") if cases else None
    if not isinstance(metadata, dict):
        raise ValueError("Matched plan lacks generated source metadata")
    _check_metadata(metadata, metadata.get("frame_count", -1), metadata.get("seed", -1), metadata.get("stream_id", -1))

    names, seen_hashes = set(), set()
    canonical = cases[0]
    for pair_index in range(pairs):
        pair_cases = cases[pair_index * 2:pair_index * 2 + 2]
        pair_id = f"pair-{pair_index + 1:02d}"
        expected_order = list(PAIR_BAUDS if pair_index % 2 == 0 else reversed(PAIR_BAUDS))
        if [case.get("baud") for case in pair_cases] != expected_order:
            raise ValueError(f"{pair_id} baud order is not the declared alternating matched order")
        if [case.get("matched_pair_position") for case in pair_cases] != [0, 1]:
            raise ValueError(f"{pair_id} exposure positions are duplicated or out of order")
        if any(case.get("matched_pair_id") != pair_id for case in pair_cases):
            raise ValueError(f"Pair identifier does not match exposure order for {pair_id}")
        for case in pair_cases:
            if case.get("name") in names:
                raise ValueError("Workload names must be unique")
            names.add(case["name"])
            for key, value in CASE_COMMON.items():
                if case.get(key) != value:
                    raise ValueError(f"{pair_id} workload {key!r} differs from the controlled profile")
            if case.get("bit_count") != tx.get("symbol_capacity"):
                raise ValueError("Every condition must upload the same complete source ring")
            if case.get("bits_file") != pair_cases[0].get("bits_file"):
                raise ValueError("Matched pair must use the same packed symbol file")
            bit_hash = case.get("generated_bits_sha256")
            if bit_hash != matched.get("shared_source_sha256"):
                raise ValueError("Matched condition source hash differs from the declared shared source")
            seen_hashes.add(bit_hash)
            if case.get("stimulus") != pair_cases[0].get("stimulus"):
                raise ValueError("Matched conditions must have identical frame metadata")
            for suffix in ("reference_pcm_file", "reference_pcm_sha256", "boxcar_pcm_file", "boxcar_pcm_sha256"):
                if case.get(suffix) != pair_cases[0].get(suffix):
                    raise ValueError("Matched conditions must share reference files and hashes")
            for suffix in ("bits_file", "stimulus", "reference_pcm_file", "reference_pcm_sha256",
                           "boxcar_pcm_file", "boxcar_pcm_sha256"):
                if case.get(suffix) != canonical.get(suffix):
                    raise ValueError("All matched pairs must share one source stream and its references")
    if len(seen_hashes) != 1:
        raise ValueError("Plan does not use one shared stimulus hash")


def _stimulus_manifest(metadata: dict, files: dict[str, str]) -> dict:
    return {"schema": "cyd-sdr-metal-stimuli/1", "records": [{
        "prefix": "stimulus/stream",
        "metadata": metadata,
        "files": {
            "stimulus/stream-symbols.bits": files["stimulus/stream-symbols.bits"],
            "stimulus/stream-reference.pcm": files["stimulus/stream-reference.pcm"],
            "stimulus/stream-boxcar.pcm": files["stimulus/stream-boxcar.pcm"],
        },
    }]}


def build_bundle(output: Path, core: Path, pairs: int, frames: int, seed: int, stream_id: int,
                 use_wsl: bool = False, expected_core_sha256: str | None = None) -> dict:
    output, core = output.resolve(), core.resolve()
    if output.exists():
        raise FileExistsError(f"Refusing to overwrite matched-experiment bundle: {output}")
    if not core.is_file():
        raise FileNotFoundError(f"Pinned host core not found: {core}; build it using protocol-manifest-metal.json")
    expected_core_sha256 = expected_core_sha256 or pinned_core_sha256()
    core_sha = digest(core)
    if core_sha != expected_core_sha256:
        raise ValueError(f"Host core SHA-256 differs from the declared pin: {core_sha}")
    if not 1 <= frames <= 1000 or not 0 <= seed <= 0xFFFFFFFF or not 0 <= stream_id <= 255:
        raise ValueError("Frame count, seed or stream ID is outside the emitter bounds")
    output.mkdir(parents=True)
    stimulus_dir = output / "stimulus"
    stimulus_dir.mkdir()
    prefix = stimulus_dir / "stream"
    from audio_mvp_simulate import executable_path
    command_args = ["--emit", executable_path(prefix, use_wsl), str(SOURCE["source_rate_hz"]),
        str(SOURCE["channels"]), str(SOURCE["oversample"]), str(SOURCE["payload_bits"]),
        str(BAUD_LOW), str(frames), str(seed), str(stream_id)]
    code, metadata, command = invoke_core(core, use_wsl, command_args, stimulus_dir)
    if code != 0:
        raise RuntimeError("Pinned core did not generate the deterministic stimulus; stdout/stderr are retained")
    _check_metadata(metadata, frames, seed, stream_id)

    file_names = {
        "stimulus/stream-symbols.bits": stimulus_dir / "stream-symbols.bits",
        "stimulus/stream-reference.pcm": stimulus_dir / "stream-reference.pcm",
        "stimulus/stream-boxcar.pcm": stimulus_dir / "stream-boxcar.pcm",
    }
    file_hashes = {}
    for relative, path in file_names.items():
        if not path.is_file():
            raise RuntimeError(f"Core omitted generated artifact: {path.name}")
        file_hashes[relative] = digest(path)
    if file_names["stimulus/stream-symbols.bits"].stat().st_size != metadata["packed_bytes"]:
        raise ValueError("Packed source length differs from generator receipt")
    if file_names["stimulus/stream-reference.pcm"].stat().st_size != metadata["pcm_bytes"]:
        raise ValueError("PCM reference length differs from generator receipt")
    if file_names["stimulus/stream-boxcar.pcm"].stat().st_size != metadata["pcm_bytes"]:
        raise ValueError("Boxcar reference length differs from generator receipt")

    plan = make_plan(metadata, file_hashes, pairs)
    manifest = _stimulus_manifest(metadata, file_hashes)
    plan_path = output / "plan.json"
    manifest_path = output / "stimulus-manifest.json"
    plan_path.write_text(json.dumps(plan, indent=2) + "\n", encoding="utf-8")
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    builder_path = Path(__file__)
    receipt = {
        "schema": "cyd-sdr-metal-matched-pair-bundle/1",
        "evidence_class": "GENERATED_STIMULUS_AND_FINITE_PLAN",
        "no_RF_measurement": True,
        "core_path": str(core),
        "core_sha256": core_sha,
        "builder_sha256": digest(builder_path),
        "generator_command": command,
        "generator_metadata": metadata,
        "file_sha256": file_hashes,
        "plan_sha256": digest(plan_path),
        "stimulus_manifest_sha256": digest(manifest_path),
        "pair_count": pairs,
        "exposure_count": pairs * 2,
        "rate_order": [case["baud"] for case in plan["workloads"]],
        "scope": "Offline generated source/plan only; no serial port, board, or RF operation.",
    }
    (output / "bundle-receipt.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    validate_bundle(output)
    return receipt


def validate_bundle(folder: Path) -> dict:
    folder = folder.resolve()
    plan_path, manifest_path = folder / "plan.json", folder / "stimulus-manifest.json"
    receipt_path = folder / "bundle-receipt.json"
    for path in (plan_path, manifest_path, receipt_path):
        if not path.is_file():
            raise ValueError(f"Incomplete matched bundle: missing {path.name}")
    plan = json.loads(plan_path.read_text(encoding="utf-8"))
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    receipt = json.loads(receipt_path.read_text(encoding="utf-8"))
    validate_plan(plan)
    if manifest.get("schema") != "cyd-sdr-metal-stimuli/1" or len(manifest.get("records", [])) != 1:
        raise ValueError("Expected one-source-stream generated stimulus manifest")
    record = manifest["records"][0]
    if record.get("metadata") != plan["workloads"][0].get("stimulus"):
        raise ValueError("Stimulus manifest metadata differs from capture plan")
    if receipt.get("schema") != "cyd-sdr-metal-matched-pair-bundle/1" or receipt.get("no_RF_measurement") is not True:
        raise ValueError("Bundle receipt is not a generated-only matched plan")
    if receipt.get("plan_sha256") != digest(plan_path) or receipt.get("stimulus_manifest_sha256") != digest(manifest_path):
        raise ValueError("Plan or stimulus-manifest digest differs from bundle receipt")
    if receipt.get("rate_order") != [case["baud"] for case in plan["workloads"]]:
        raise ValueError("Plan baud order differs from bundle receipt")
    if receipt.get("file_sha256") != record.get("files"):
        raise ValueError("Bundle file hashes differ from stimulus manifest")
    if receipt.get("pair_count") != plan["matched_experiment"]["pair_count"]:
        raise ValueError("Bundle pair count differs from capture plan")
    for relative, expected in record.get("files", {}).items():
        path = (folder / relative).resolve()
        if not path.is_file() or digest(path) != expected:
            raise ValueError(f"Stimulus artifact is absent or changed: {relative}")
    return {"status": "PASS", "pair_count": plan["matched_experiment"]["pair_count"],
        "exposure_count": len(plan["workloads"]), "source_sha256": plan["matched_experiment"]["shared_source_sha256"],
        "plan_sha256": digest(plan_path), "stimulus_manifest_sha256": digest(manifest_path)}


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    build = sub.add_parser("build", help="Generate one fixed OSR16 stream and an alternating paired capture plan")
    build.add_argument("--core", type=Path, default=_repository_root() / ".pio/sdr-model-test-metal")
    build.add_argument("--output", type=Path, required=True)
    build.add_argument("--pairs", type=int, default=20)
    build.add_argument("--frames", type=int, default=DEFAULT_FRAMES)
    build.add_argument("--seed", type=int, default=DEFAULT_SEED)
    build.add_argument("--stream-id", type=int, default=DEFAULT_STREAM_ID)
    build.add_argument("--wsl", action="store_true")
    build.add_argument("--expected-core-sha256")
    check = sub.add_parser("validate", help="Verify a generated plan and its immutable source files without hardware")
    check.add_argument("bundle", type=Path)
    args = parser.parse_args(argv)
    if args.command == "build":
        receipt = build_bundle(args.output, args.core, args.pairs, args.frames, args.seed,
            args.stream_id, args.wsl, args.expected_core_sha256)
        print(json.dumps({"status": "PASS", "bundle": str(args.output.resolve()),
            "pair_count": receipt["pair_count"], "exposure_count": receipt["exposure_count"],
            "shared_source_sha256": receipt["file_sha256"]["stimulus/stream-symbols.bits"],
            "plan_sha256": receipt["plan_sha256"]}, indent=2))
        return 0
    print(json.dumps(validate_bundle(args.bundle), indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

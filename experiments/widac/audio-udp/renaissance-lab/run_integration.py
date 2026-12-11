#!/usr/bin/env python3
"""Couple actual production C cores to a source-derived, explicitly abstract USB model.

No hardware, sockets, USB device access, or Windows audio activity is performed.
The source FIFO, task timings, endpoint memory and host SOF are deterministic
models. TinyUSB packet-size control is the exact specialized pinned decision,
not a substitute for hardware or FreeRTOS qualification.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile
import time

HERE = Path(__file__).resolve().parent
AUDIO = HERE.parent
CORE = AUDIO / "protocol"
MAIN = AUDIO / "firmware" / "main"
UAC = AUDIO / "firmware" / "components" / "usb_device_uac" / "include"
FILES = [
    CORE / "widac_frame_ring.c", CORE / "widac_frame_ring.h",
    CORE / "widac_clock_candidate.h", CORE / "widac_jitter.c", CORE / "widac_jitter.h",
    CORE / "widac_adaptive_playout.c", CORE / "widac_adaptive_playout.h",
    CORE / "widac_adaptive_clock.c", CORE / "widac_adaptive_clock.h",
    CORE / "widac_resampler.c", CORE / "widac_resampler.h",
    CORE / "widac_audio_recovery.c", CORE / "widac_audio_recovery.h",
    MAIN / "widac_packet_recovery.h", UAC / "widac_mic_service.h",
    HERE / "integration_lab.c", Path(__file__).resolve(),
]
CFILES = [CORE / name for name in (
    "widac_frame_ring.c", "widac_jitter.c", "widac_adaptive_playout.c",
    "widac_adaptive_clock.c", "widac_resampler.c", "widac_audio_recovery.c")]


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def command(args, timeout=1800):
    p = subprocess.run([str(a) for a in args], capture_output=True, text=True, timeout=timeout)
    if p.returncode:
        raise RuntimeError(f"command failed ({p.returncode}): {args}\n{p.stdout}\n{p.stderr}")
    return p.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seconds", type=int, default=60)
    parser.add_argument("--long-seconds", type=int, default=0)
    parser.add_argument("--targets", action="store_true", help="matched 720/960/1200/1440/2400 frame sweep")
    parser.add_argument("--resilient-1200-only", action="store_true", help="only the existing guard20/current-controller/1200-frame configuration: all 14 short cases and three long clocks")
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--no-traces", action="store_true")
    parser.add_argument("--no-counterfactual", action="store_true")
    parser.add_argument("--output", type=Path, default=Path("integration.json"))
    args = parser.parse_args()
    if not 30 <= args.seconds <= 21600 or (args.long_seconds and not 30 <= args.long_seconds <= 21600):
        parser.error("durations must be 30..21600 seconds (long may be zero)")
    helper = (UAC / "widac_mic_service.h").read_text()
    if "widac_mic_service_can_produce" not in helper:
        raise SystemExit("Requires the production centered-demand helper from firmware donor 16f4345 or successor.")
    clock_header = (CORE / "widac_adaptive_clock.h").read_text()
    observer_candidates = "WIDAC_RATE_OBSERVER_TRACKING" in clock_header
    phase_observer = "widac_rate_observer_update_phase" in clock_header
    reserve_guard = "bool reserve_guard;" in (CORE / "widac_adaptive_playout.h").read_text()
    mic_recovery = reserve_guard and "widac_mic_recovery_window_note_need" in helper
    v2_control = reserve_guard and phase_observer and "widac_adaptive_asrc_set_v2_control" in clock_header
    cc = os.environ.get("CC") or shutil.which("gcc") or shutil.which("cc")
    if not cc:
        raise SystemExit("A C11 GCC/Clang compiler is required.")
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(CORE),
             "-I", str(MAIN), "-I", str(UAC)]
    if observer_candidates:
        flags += ["-DWIDAC_INTEGRATION_OBSERVER_CANDIDATES=1"]
    if phase_observer:
        flags += ["-DWIDAC_INTEGRATION_PHASE_OBSERVER=1"]
    if reserve_guard:
        flags += ["-DWIDAC_INTEGRATION_RESERVE_GUARD=1"]
    if mic_recovery:
        flags += ["-DWIDAC_INTEGRATION_MIC_RECOVERY=1"]
    if v2_control:
        flags += ["-DWIDAC_INTEGRATION_V2_CONTROL=1"]
    flags += ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"] if args.sanitize else ["-O3"]
    trace_root = args.output.with_suffix("").with_name(args.output.stem + "-traces")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    receipt = {
        "schema": 1,
        "domain": "production C cores coupled by deterministic virtual clocks and abstract USB endpoint",
        "physical_execution": False, "platform": platform.platform(),
        "compiler": command([cc, "--version"]).splitlines()[0], "flags": flags,
        "sources_sha256": {str(p.relative_to(AUDIO)): sha(p) for p in FILES},
        "upstream_packetizer": {
            "repository": "https://github.com/hathach/tinyusb",
            "commit": "ab4a1817907ed865b10a712b5e03e5e0a9902df5",
            "path": "src/class/audio/audio_device.c",
            "function": "audiod_tx_packet_size",
            "nominal_bytes": [188, 192, 196], "fifo_bytes": 4312,
            "blackout_events": 10, "half_fifo_low_bytes": 2152,
            "half_fifo_high_bytes": 2160,
            "implementation_scope": "source-derived specialization, not the full compiled USB stack",
        },
        "predeclared_gates": {
            "ownership": "source FIFO, TX/RX rings, adaptive packet queue, UAC pending and endpoint FIFO all conserve",
            "policy_boundaries": "exact pinned packet-size boundaries and actual centered eligibility helper",
            "centered_nominal": "centered integrated profiles at nominal clocks: zero post-prime ring hard zeros, ring drops, pending replacement and abstract endpoint no-packet/underfilled events",
            "centered_constant_200": "same conditions for +/-200 ppm cases; retained failures are not waived",
            "prefill_preserved": "all complete first 10 ms windows still contain default startup silence; no physical startup pass",
            "adverse_cases": "all outcomes retained, including capacity demand bias and out-of-range clocks",
            "microphone_recovery_hypothesis": "zero nominal activations, fewer aggregate no-packet events over all ten cluster phases without increasing ring hard zeros; retain every phase and any added latency even when not selected",
        },
        "observer_candidates_available": observer_candidates,
        "phase_observer_available": phase_observer, "reserve_guard_available": reserve_guard,
        "microphone_recovery_available": mic_recovery, "v2_control_available": v2_control,
    }
    try:
        receipt["git_head"] = command(["git", "-C", str(HERE), "rev-parse", "HEAD"]).strip()
        receipt["git_tree"] = command(["git", "-C", str(HERE), "rev-parse", "HEAD^{tree}"]).strip()
    except (OSError, RuntimeError):
        receipt["git_head"] = receipt["git_tree"] = None
    started = time.monotonic()
    with tempfile.TemporaryDirectory(prefix="widac-integration-") as tmp:
        binary = Path(tmp) / ("integration.exe" if os.name == "nt" else "integration")
        command([cc, *flags, *CFILES, HERE / "integration_lab.c", "-lm", "-o", binary])
        receipt["binary_sha256"] = sha(binary)
        receipt["policy_boundaries"] = json.loads(command([binary, "--policy-test"]))
        receipt["profile_names"] = json.loads(command([binary, "--profiles"]))
        profile_ids = {name: i for i, name in enumerate(receipt["profile_names"])}

        def replay(seconds, mode=-1, scenario=-1, target=0, counterfactual=False, group="pinned", fault_phase=0):
            directory = trace_root / group
            if not args.no_traces:
                directory.mkdir(parents=True, exist_ok=True)
            out = command([binary, seconds, mode, scenario,
                           "" if args.no_traces else directory, target, int(counterfactual), fault_phase])
            rows = [json.loads(line) for line in out.splitlines() if line.strip()]
            for row in rows:
                row["population"] = group
            return rows

        if args.resilient_1200_only and "integrated-guarded-resilient-centered" not in profile_ids:
            raise RuntimeError("The bounded resilient-1200 configuration requires the actual guarded centered core.")
        receipt["configuration_mapping"] = {
            "firmware_profile": "resilient-1200-centered",
            "base_lab_profile": "integrated-guarded-resilient-centered",
            "target_override_frames": 1200, "queue_minimum_ms": 20,
            "queue_maximum_ms": 40, "observer": "STABLE0", "v2_control": False,
            "hybrid_refill": False, "configuration_only": args.resilient_1200_only,
            "available": "integrated-guarded-resilient-centered" in profile_ids,
        }
        receipt["cases"] = [] if args.resilient_1200_only else replay(args.seconds)
        receipt["configuration_cases"] = []
        if "integrated-guarded-resilient-centered" in profile_ids:
            receipt["configuration_cases"] = replay(
                args.seconds, profile_ids["integrated-guarded-resilient-centered"],
                target=1200, group="resilient-1200")
        receipt["fixed48_counterfactual"] = []
        if not args.no_counterfactual and not args.resilient_1200_only:
            for mode in (2, 4, 5):
                for scenario in (0, 1, 4):
                    receipt["fixed48_counterfactual"] += replay(
                        args.seconds, mode, scenario, counterfactual=True, group="fixed48")
        receipt["target_sweep"] = []
        if args.targets and not args.resilient_1200_only:
            for target in (720, 960, 1200, 1440, 2400):
                for scenario in (0, 4, 6):
                    receipt["target_sweep"] += replay(
                        args.seconds, 5, scenario, target=target, group="target-sweep")
        if args.targets and not args.resilient_1200_only:
            for name in ("integrated-guarded-centered", "integrated-guarded-resilient-centered"):
                if name in profile_ids:
                    for target in (720, 960, 1200, 1440, 2400):
                        for scenario in (0, 4, 5, 6, 9):
                            receipt["target_sweep"] += replay(
                                args.seconds, profile_ids[name], scenario, target=target,
                                group=f"selected-target-{name}")
        receipt["microphone_task_phase_pool"] = []
        if mic_recovery and not args.resilient_1200_only:
            for phase in range(10):
                for name in ("integrated-guarded-centered", "integrated-guarded-capacity",
                             "integrated-guarded-recovery-centered", "integrated-guarded-resilient-centered",
                             "integrated-guarded-recovery-resilient-centered"):
                    receipt["microphone_task_phase_pool"] += replay(
                        args.seconds, profile_ids[name], 13, group=f"mic-task-phase-{phase}", fault_phase=phase)
        receipt["long_cases"] = []
        if args.long_seconds and not args.resilient_1200_only:
            for mode in (1, 2, 3, 4, 5, 8):
                for scenario in (1, 2, 4):
                    receipt["long_cases"] += replay(args.long_seconds, mode, scenario, group="long")
            for name in ("integrated-stableq16-gentle-centered", "integrated-tracking-gentle-centered",
                         "integrated-tracking-phase-centered", "integrated-tracking-phase-gentle-centered",
                         "integrated-tracking-phase-v2-centered"):
                if name in profile_ids:
                    receipt["long_cases"] += replay(args.long_seconds, profile_ids[name], 4, group="long-observers")
            for name in ("integrated-guarded-centered", "integrated-guarded-resilient-centered",
                         "integrated-guarded-v2-centered", "integrated-guarded-resilient-v2-centered",
                         "guarded-balanced-v2-no-feedforward", "guarded-resilient-v2-no-feedforward"):
                if name in profile_ids:
                    for scenario in (1, 2, 4):
                        receipt["long_cases"] += replay(
                            args.long_seconds, profile_ids[name], scenario, group="long-guarded")
        if args.long_seconds and "integrated-guarded-resilient-centered" in profile_ids:
            for scenario in (1, 2, 4):
                receipt["long_cases"] += replay(
                    args.long_seconds, profile_ids["integrated-guarded-resilient-centered"],
                    scenario, target=1200, group="long-resilient-1200")
    actual = receipt["cases"] + receipt["configuration_cases"] + receipt["long_cases"]
    all_rows = actual + receipt["fixed48_counterfactual"] + receipt["target_sweep"] + receipt["microphone_task_phase_pool"]
    centered_names = ("integrated-centered", "integrated-low-centered",
                      "integrated-resilient-centered", "integrated-linear-centered",
                      "integrated-fir8-centered", "integrated-guarded-centered",
                      "integrated-guarded-resilient-centered", "integrated-guarded-recovery-centered",
                      "integrated-guarded-recovery-resilient-centered", "integrated-guarded-v2-centered",
                      "integrated-guarded-resilient-v2-centered", "guarded-balanced-v2-no-feedforward",
                      "guarded-resilient-v2-no-feedforward")
    nominal = [r for r in actual if r["profile"] in centered_names and r["scenario"] == "nominal"]
    constant = [r for r in actual if r["profile"] in centered_names and
                r["scenario"] in ("independent_plus200_minus200", "independent_minus200_plus200")]
    def clean(row):
        return all(row[k] == 0 for k in (
            "ring_hard_zero_frames", "ring_drop_frames", "pending_overwrite_frames",
            "usb_no_packet_events", "linear_underfilled_transfer_frames"))
    receipt["gates"] = {
        "ownership": all(r["ownership_conservation"] == "PASS" for r in all_rows),
        "policy_boundaries": receipt["policy_boundaries"]["status"] == "PASS",
        "centered_nominal": all(clean(r) for r in nominal),
        "centered_constant_200": all(clean(r) for r in constant),
        "prefill_preserved": all(r["first_10ms_silent_slices"] == r["first_10ms_slices"]
                                and r["first_slice_unknown_frames"] == 0 for r in all_rows),
    }
    receipt["microphone_recovery_comparison"] = []
    for base, candidate in (
            ("integrated-guarded-centered", "integrated-guarded-recovery-centered"),
            ("integrated-guarded-resilient-centered", "integrated-guarded-recovery-resilient-centered")):
        reference = [r for r in receipt["microphone_task_phase_pool"] if r["profile"] == base]
        recovered = [r for r in receipt["microphone_task_phase_pool"] if r["profile"] == candidate]
        if not reference or not recovered:
            continue
        summary = {"reference": base, "candidate": candidate, "phases": len(reference)}
        for label, group in (("reference", reference), ("candidate", recovered)):
            summary[label + "_no_packet_events"] = sum(r["usb_no_packet_events"] for r in group)
            summary[label + "_ring_hard_zero_frames"] = sum(r["ring_hard_zero_frames"] for r in group)
            summary[label + "_source_usb_to_host_max_ms"] = max(r["source_usb_to_host_max_ms"] for r in group)
            summary[label + "_callback_to_host_max_ms"] = max(r["callback_to_host_max_ms"] for r in group)
            summary[label + "_activations"] = sum(r["mic_recovery_activations"] for r in group)
        nominal_candidate = [r for r in receipt["cases"] if r["profile"] == candidate and r["scenario"] == "nominal"]
        summary["nominal_no_activation"] = bool(nominal_candidate) and all(
            r["mic_recovery_activations"] == 0 for r in nominal_candidate)
        summary["predeclared_benefit_hypothesis"] = (
            summary["nominal_no_activation"] and
            summary["candidate_no_packet_events"] < summary["reference_no_packet_events"] and
            summary["candidate_ring_hard_zero_frames"] <= summary["reference_ring_hard_zero_frames"])
        summary["physical_qualification"] = "NOT RUN"
        receipt["microphone_recovery_comparison"].append(summary)
    receipt["aggregate_virtual_hours"] = sum(r["seconds"] for r in all_rows) / 3600
    receipt["elapsed_host_seconds"] = time.monotonic() - started
    receipt["occupancy_traces"] = []
    if not args.no_traces:
        for path in sorted(trace_root.rglob("*.csv")):
            with path.open(encoding="utf-8") as handle:
                header = handle.readline().strip()
                sample = handle.readline().strip().split(",")
            if not header.startswith("time_ms,queue_packets,ring_frames,usb_fifo_frames,") or len(sample) != 12:
                raise RuntimeError(f"invalid trace: {path}")
            receipt["occupancy_traces"].append(
                {"path": str(path.relative_to(trace_root)), "bytes": path.stat().st_size, "sha256": sha(path)})
    receipt["limitations"] = [
        "Only DSP, transport and microphone handoff/eligibility/recovery policy cores are actual production C. Scheduling/FIFO/host models are deterministic abstractions.",
        "abstract_endpoint_handoff25ms_stall suppresses application handoff with packetizer still active. This is not a full DWC2 ISR stall; the actual callbacks are adjacent in pinned TinyUSB.",
        "microphone_task stalls delay only production while endpoint callbacks and FIFO consumption continue. Periodic production catches up missed modeled deadlines; demand production preserves one pending block.",
        "The optional3ms-need/250ms-capacity recovery policy cannot prevent the first unforeseen task stall. Its10-phase cluster pool includes phases with no improvement and must be assessed for ASRC and latency regressions.",
        "47/48/49 packet sizing follows pinned source; full TinyUSB, DWC2 interrupt timing and Windows WASAPI are not executed.",
        "A no-packet event and an underfilled linear-buffer request are separate model outcomes, neither a measured host position discontinuity.",
        "An underfilled transfer suffix is unknown/stale, never claimed as original delivery or hard-zero generation.",
        "Source-epoch pending fencing is disabled for original/clock-v2 profiles and enabled for new profiles; already enqueued old FIFO audio remains separately counted.",
        "The endpoint close/reopen scenario clears and prefills the modeled FIFO; it does not represent USB bus suspend/resume.",
        "Packet-to-host age begins at packet production. Source-USB-to-packet and source-USB-to-host ages track the leading supported input through both actual ASRCs and modeled FIFOs, with packet-granularity tags; none includes real application or WASAPI buffering.",
        "FIFO ages include a deterministic 100 us microphone task notification latency; this is a scenario input, not measured ESP32 scheduling.",
        "First 10 ms startup silence retains default 539-frame FIFO prefill. No strict R27/R28 startup acceptance is established.",
        "Higher-order resampling and PLC do not turn ring-supported or generated frames into proven original-source delivery.",
        "Time-varying drift and severe loss can fail quality while all accounting gates pass; inspect every retained case.",
        "Observer variants name their combined factors; phase projection and gentle servo are separately selectable. They remain laboratory candidates.",
        "Guarded profiles change only the explicit queue reserve hold rule, leaving the ASRC target fixed. Default transport remains unguarded until comparison justifies selection.",
        "The two no-feedforward v2-control candidates disable the observer entirely, matching firmware balanced-v2 and resilient-v2. Stable-observer v2-control rows remain separate comparison factors; available estimates and applied-rate callback counts are separate.",
        "resilient-1200-centered uses the existing guarded resilient/current-controller pipeline with only its fixed ring target changed from 1440 to 1200. The bounded-only mode runs all 14 short scenarios and the same three long clocks; it changes no algorithms, thresholds or populations.",
    ]
    args.output.write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    print("INTEGRATION_POLICY " + json.dumps(receipt["policy_boundaries"], sort_keys=True))
    for comparison in receipt["microphone_recovery_comparison"]:
        print("INTEGRATION_MIC_RECOVERY " + json.dumps(comparison, sort_keys=True))
    keys = ("profile", "scenario", "seconds", "target_frames", "usb_flow_model", "population",
            "ring_hard_zero_frames", "ring_priming_zero_frames", "ring_drop_frames",
            "source_asrc_hard_zero_frames", "generated_gap_packets",
            "usb_frame_rate_offset_ppm", "usb_no_packet_events", "pending_overwrite_frames",
            "linear_underfilled_transfer_frames", "preceding_epoch_fifo_frames",
            "partial_suffix_discard_frames", "observer_estimate_ppm_final",
            "correction_saturated_callbacks", "mean_correction_change_ppm",
            "packet_to_host_p50_ms_lower", "packet_to_host_p99_ms_lower",
            "packet_to_host_max_ms", "callback_to_host_p50_ms_lower",
            "source_usb_to_packet_p50_ms_lower", "source_usb_to_packet_p99_ms_lower",
            "source_usb_to_host_p50_ms_lower", "source_usb_to_host_p99_ms_lower", "source_usb_to_host_max_ms",
            "first_10ms_silent_slices", "first_10ms_slices", "fault_phase",
            "microphone_task_block_episodes", "mic_recovery_activations", "mic_recovery_boosted_productions",
            "v2_control", "feedforward_enabled", "applied_rate_callbacks")
    for row in all_rows:
        print("INTEGRATION_CASE " + json.dumps({k: row[k] for k in keys}, sort_keys=True))
    print(json.dumps({"output": str(args.output), "gates": receipt["gates"],
                      "aggregate_virtual_hours": receipt["aggregate_virtual_hours"]}, sort_keys=True))
    return 0 if all(receipt["gates"].values()) else 1


if __name__ == "__main__":
    raise SystemExit(main())

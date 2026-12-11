#!/usr/bin/env python3
"""Build actual C cores and replay fixed independent disturbance populations.

Requires C11 GCC/Clang (MinGW-w64 GCC on Windows). No device, socket or RF use.
The optional long campaign is additional to the same 140-case short population, including the unguarded reserve reference.
Strict physical startup acceptance is neither emulated nor altered.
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
CORE = HERE.parent / "protocol"
SOURCES = [
    CORE / "widac_adaptive_playout.c", CORE / "widac_adaptive_playout.h",
    CORE / "widac_duplex_schedule.c", CORE / "widac_duplex_schedule.h",
    CORE / "widac_frame_ring.c", CORE / "widac_frame_ring.h",
    CORE / "widac_jitter.c", CORE / "widac_jitter.h", CORE / "widac_clock_candidate.h",
    HERE / "transport_test.c", HERE / "transport_lab.c", HERE / "transport_duplex_test.c",
    Path(__file__).resolve(),
]


def run(cmd, timeout=900):
    result = subprocess.run([str(x) for x in cmd], capture_output=True, text=True, timeout=timeout)
    if result.returncode:
        raise RuntimeError(f"command failed ({result.returncode}): {cmd}\n"
                           f"{result.stdout}\n{result.stderr}")
    return result.stdout


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seconds", type=int, default=120)
    parser.add_argument("--long-seconds", type=int, default=0)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--no-traces", action="store_true", help="omit bounded 100 ms occupancy CSVs")
    parser.add_argument("--output", type=Path, default=Path("transport-results.json"))
    args = parser.parse_args()
    if not 40 <= args.seconds <= 21600:
        parser.error("--seconds must be 40..21600")
    if args.long_seconds and not 40 <= args.long_seconds <= 21600:
        parser.error("--long-seconds must be 0 or 40..21600")
    cc = os.environ.get("CC") or shutil.which("gcc") or shutil.which("cc")
    if not cc:
        raise SystemExit("A C11 GCC/Clang compiler is required.")
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(CORE)]
    flags += ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"] if args.sanitize else ["-O3"]
    receipt = {
        "schema": 1, "domain": "host production C cores and deterministic virtual clocks",
        "physical_execution": False, "strict_R27_R28_startup_policy": "unchanged; NOT RUN",
        "compiler": run([cc, "--version"]).splitlines()[0],
        "platform": platform.platform(), "flags": flags,
        "sources_sha256": {str(p.relative_to(HERE.parent)): sha(p) for p in SOURCES},
        "protocol": "existing v1, no extension", "scenarios_per_matrix": 10,
        "predeclared_gates": {
            "ownership": "all runtime conservation assertions and bounded queue checks",
            "boundaries": "all production-core boundary/invariant fixtures",
            "nominal": "all new modes: zero ring drops and post-priming hard zeros",
            "constant_clock": "all new modes: zero ring drops and hard zeros at TX/RX +/-200 ppm",
            "faults": "retain every outcome; no blanket no-loss gate for intentional faults",
            "reserve_guard_hypothesis": "fixed queue reserve above ring low water should reduce late rejection; compare six guarded modes with the six exact unguarded modes on identical packet populations",
            "physical": "NOT RUN, cannot be inferred from these gates",
        },
    }
    try:
        receipt["git_head"] = run(["git", "-C", str(HERE), "rev-parse", "HEAD"]).strip()
    except (OSError, RuntimeError):
        receipt["git_head"] = None
    started = time.monotonic()
    trace_dir = args.output.with_suffix("").with_name(args.output.stem + "-traces")
    if not args.no_traces:
        trace_dir.mkdir(parents=True, exist_ok=True)
    trace_args = [] if args.no_traces else [trace_dir]
    receipt["occupancy_trace_directory"] = None if args.no_traces else str(trace_dir)
    suffix = ".exe" if os.name == "nt" else ""
    with tempfile.TemporaryDirectory(prefix="widac-transport-") as tmp:
        build = Path(tmp)
        test = build / ("transport_test" + suffix)
        lab = build / ("transport_lab" + suffix)
        duplex = build / ("transport_duplex_test" + suffix)
        commands = [
            [cc, *flags, CORE / "widac_adaptive_playout.c", CORE / "widac_jitter.c",
             HERE / "transport_test.c", "-o", test],
            [cc, *flags, CORE / "widac_adaptive_playout.c", CORE / "widac_jitter.c",
             CORE / "widac_frame_ring.c", HERE / "transport_lab.c", "-lm", "-o", lab],
            [cc, *flags, CORE / "widac_duplex_schedule.c",
             HERE / "transport_duplex_test.c", "-o", duplex],
        ]
        for cmd in commands:
            run(cmd)
        receipt["boundary"] = json.loads(run([test]))
        receipt["duplex_schedule"] = json.loads(run([duplex]))
        receipt["binaries_sha256"] = {p.name: sha(p) for p in (test, lab, duplex)}
        receipt["cases"] = [json.loads(line) for line in run([lab, args.seconds, -1, -1, *trace_args]).splitlines() if line]
        receipt["long_cases"] = []
        if args.long_seconds:
            for mode in (1, 3, 6, 7, 9, 13):
                for scenario in (1, 2, 3):
                    row = json.loads(run([lab, args.long_seconds, mode, scenario, *trace_args]))
                    receipt["long_cases"].append(row)
    if not args.no_traces:
        receipt["occupancy_traces"] = []
        for path in sorted(trace_dir.glob("transport-*.csv")):
            with path.open(encoding="utf-8") as handle:
                header = handle.readline().strip()
                sample = handle.readline().strip().split(",")
            if header != "time_ms,queue_packets,ring_frames,reserve_packets,state,asrc_ppm,hard_zero_frames,gap_packets,session" or len(sample) != 9:
                raise RuntimeError(f"invalid occupancy trace: {path}")
            receipt["occupancy_traces"].append(
                {"name": path.name, "bytes": path.stat().st_size, "sha256": sha(path)})
    all_rows = receipt["cases"] + receipt["long_cases"]
    nominal = [r for r in all_rows if r["mode"] not in ("legacy", "clock_v2") and r["scenario"] == "nominal"]
    constant = [r for r in all_rows if r["mode"] not in ("legacy", "clock_v2") and
                r["scenario"] in ("tx_plus200_rx_minus200", "tx_minus200_rx_plus200")]
    receipt["gates"] = {
        "ownership": all(r["ownership_conservation"] == "PASS" for r in all_rows),
        "boundaries": receipt["boundary"]["status"] == "PASS",
        "nominal": all(r["hard_zero_frames"] == 0 and r["ring_drop_frames"] == 0 for r in nominal),
        "constant_clock": all(r["hard_zero_frames"] == 0 and r["ring_drop_frames"] == 0 for r in constant),
    }
    receipt["aggregate_virtual_hours"] = sum(r["seconds"] for r in all_rows) / 3600
    receipt["elapsed_host_seconds"] = time.monotonic() - started
    receipt["limitations"] = [
        "ASRC and packet cores are real; FreeRTOS scheduling, USB FIFOs and Windows buffering are not emulated.",
        "The 250 ms pre-capture warmup excludes strict startup qualification; first app audio is not host startup.",
        "Unguarded queue reserve is opportunistic; guarded modes hold a low queue except ring emergency. Reported age ends at ASRC pre-read.",
        "Guarded modes are opt-in experiments; production defaults preserve the previously measured opportunistic behavior pending qualification.",
        "Age/residence quantiles are lower bounds of 1 ms histogram buckets; final bucket includes ages >=511 ms.",
        "Source-stall scenario deliberately delays production by 15 ms every 400 packets; average rate exceeds the +/-2000 ppm ASRC correction range.",
        "Sequence gaps cannot identify source omission versus network loss without independent source evidence.",
        "Duplex result exercises the bounded scheduler only; no full-duplex firmware or radio qualification follows.",
    ]
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    print("TRANSPORT_BOUNDARY " + json.dumps(receipt["boundary"], sort_keys=True))
    print("TRANSPORT_DUPLEX " + json.dumps(receipt["duplex_schedule"], sort_keys=True))
    fields = ("mode", "scenario", "seconds", "injected_loss", "rejected",
              "generated_gap_packets", "resync_missing_packets", "discarded_received_packets",
              "hard_zero_frames", "priming_zero_frames", "ring_drop_frames", "max_queue_packets",
              "residence_p50_ms_lower_bound", "residence_p99_ms_lower_bound", "residence_max_ms",
              "packet_to_asrc_age_p50_ms_lower_bound", "packet_to_asrc_age_p99_ms_lower_bound",
              "packet_to_asrc_age_max_ms", "recovery_max_ms", "target_increases", "target_decreases")
    for row in all_rows:
        print("TRANSPORT_CASE " + json.dumps({k: row[k] for k in fields}, sort_keys=True))
    print(json.dumps({"output": str(args.output), "gates": receipt["gates"],
                      "aggregate_virtual_hours": receipt["aggregate_virtual_hours"]}, sort_keys=True))
    return 0 if all(receipt["gates"].values()) else 1


if __name__ == "__main__":
    raise SystemExit(main())

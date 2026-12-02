#!/usr/bin/env python3
"""Compile the actual shared cores and execute the bounded offline laboratory."""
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


def command(args):
    return subprocess.check_output([str(x) for x in args], text=True)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--compiler", default=os.environ.get("CC", "gcc"))
    ap.add_argument("--ring-seconds", type=int, default=120)
    ap.add_argument("--pipeline-seconds", type=int, default=120)
    ap.add_argument("--sanitize", action="store_true")
    ap.add_argument("--output", type=Path, required=True)
    args = ap.parse_args()
    if not 11 <= args.ring_seconds <= 7200 or not 30 <= args.pipeline_seconds <= 7200:
        ap.error("ring duration 11..7200, pipeline duration 30..7200 seconds")
    cc = shutil.which(args.compiler)
    if not cc:
        ap.error("C11 GCC/Clang toolchain not found; on Windows use MinGW-w64 GCC")
    source = [CORE / name for name in ("widac_frame_ring.c", "widac_frame_ring.h",
              "widac_clock_candidate.h", "widac_jitter.c", "widac_jitter.h", "widac_wire.h")]
    source += [HERE / name for name in ("clock_lab.c", "pipeline_lab.c", "clock_core_test.c", "run.py", "interpolation_study.py")]
    try:
        revision = subprocess.check_output(["git", "-C", str(HERE), "rev-parse", "HEAD"], text=True, stderr=subprocess.DEVNULL).strip()
    except (OSError, subprocess.CalledProcessError):
        revision = None
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-O1" if args.sanitize else "-O3"]
    if args.sanitize:
        flags += ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    result = {"schema": "widac-clock-lab-v1", "classification": "SYNTHETIC_NOT_PHYSICAL",
              "source_revision": revision, "platform": platform.platform(),
              "compiler": command([cc, "--version"]).splitlines()[0], "flags": flags,
              "ring_seed": 123456789, "pipeline_seed": 0x594d4143,
              "source_sha256": {str(p.relative_to(HERE.parent).as_posix()): digest(p) for p in source}}
    with tempfile.TemporaryDirectory(prefix="widac-clock-") as td:
        td = Path(td)
        for name, duration, jitter in [("clock_core_test", None, False),
                                       ("clock_lab", args.ring_seconds, False),
                                       ("pipeline_lab", args.pipeline_seconds, True)]:
            binary = td / (name + (".exe" if os.name == "nt" else ""))
            sources = [CORE / "widac_frame_ring.c", HERE / (name + ".c")]
            if jitter:
                sources.append(CORE / "widac_jitter.c")
            subprocess.run([cc, *flags, "-I", str(CORE), *map(str, sources), "-lm", "-o", str(binary)], check=True)
            start = time.monotonic()
            rows = [json.loads(line) for line in command([binary] + ([] if duration is None else [duration])).splitlines()]
            result[name] = {"binary_sha256": digest(binary), "wall_seconds": time.monotonic()-start, "rows": rows}
    result["interpolation_study"] = json.loads(command([os.sys.executable, HERE / "interpolation_study.py"]))
    core = result["clock_core_test"]["rows"]
    ring = result["clock_lab"]["rows"]
    pipe = result["pipeline_lab"]["rows"]
    gates = {
        "all_sample_oracle": len(core) == 1 and core[0]["all_sample_reference_checks"] == 115200 and core[0]["max_error_lsb"] < 2.001,
        "epoch_budget": len(core) == 1 and core[0]["epoch_and_budget"] == "PASS",
        "ring_matrix": len(ring) == 15,
        "pipeline_matrix": len(pipe) == 9,
        "guarded_ring_no_hard_failure": len([r for r in ring if r["mode"] == "smoothed_pi_q32_guard"]) == 5 and all(r["hard_zero_frames"] == r["dropped_frames"] == 0 for r in ring if r["mode"] == "smoothed_pi_q32_guard"),
        "adaptive_packet_no_unexplained_loss": len([r for r in pipe if r["mode"] == 2]) == 3 and all(r["jitter_reject"] == r["rx_hard"] == r["rx_drop"] == r["tx_hard"] == r["tx_drop"] == r["host_source_drop"] == 0 and r["concealed_packets"] == r["network_loss"] and r["max_jitter_packets"] <= 10 for r in pipe if r["mode"] == 2),
    }
    result["gates"] = gates
    result["pass"] = all(gates.values())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(json.dumps({"gates": gates, "receipt": str(args.output), "pass": result["pass"]}))
    return 0 if result["pass"] else 1


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Build and execute actual target-oriented C DSP kernels offline.
No device, radio, network, HID, COM, or owner-machine access.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shlex
import subprocess
import sys

HERE = Path(__file__).resolve().parent
PROTOCOL = HERE.parent / "protocol"
SOURCES = [PROTOCOL / p for p in ("widac_frame_ring.c", "widac_resampler.c",
    "widac_audio_recovery.c", "widac_adaptive_clock.c")]

def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()

def run(command, log):
    result = subprocess.run([str(x) for x in command], capture_output=True, text=True)
    log.write_text(result.stdout + result.stderr, encoding="utf-8")
    if result.returncode:
        # Preserve full artifacts and expose bounded diagnostics in hosted logs.
        # An assertion failure must identify itself even without ZIP access.
        print("WIDAC_DSP_COMMAND_FAILURE " + json.dumps({"returncode": result.returncode,
            "command": [str(x) for x in command], "log": str(log)}), file=sys.stderr)
        print((result.stdout + result.stderr)[-16000:], file=sys.stderr, flush=True)
        raise RuntimeError(f"command failed ({result.returncode}): {command}; see {log}")
    return result.stdout

def main():
    p = argparse.ArgumentParser()
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--sanitize", action="store_true")
    p.add_argument("--audio", action="store_true")
    p.add_argument("--require-speech", action="store_true")
    p.add_argument("--clock-seconds", type=int, default=0)
    a = p.parse_args()
    a.output.mkdir(parents=True, exist_ok=False)
    cc = shlex.split(os.environ.get("CC", "gcc" if os.name == "nt" else "cc"))
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-O2", "-I", str(PROTOCOL)]
    if a.sanitize:
        flags += ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
    compiler = run(cc + ["--version"], a.output / "compiler.txt").splitlines()[0]
    executable = a.output / ("dsp-core.exe" if os.name == "nt" else "dsp-core")
    command = cc + flags + [str(x) for x in SOURCES] + [str(HERE/"dsp_core_test.c"), "-lm", "-o", str(executable)]
    run(command, a.output / "build-core.log")
    rows = [json.loads(line) for line in run([executable], a.output/"core.jsonl").splitlines()]
    rows.append(json.loads(run([sys.executable,HERE/"dsp_generate_tables.py","--verify"],a.output/"coefficient-tables.json")))
    report = {"schema": 1, "disposition": "Experimental/Draft/HOLD", "evidence_class": "host_C_execution",
        "physical_execution": False, "target_cycles_measured": False, "platform": platform.platform(),
        "compiler": compiler, "command": command, "core_sha256": digest(executable), "core": rows}
    report["candidate_selection_failures"] = [row for row in rows if row.get("accuracy_goal_pass") is False]
    report["candidate_selection_status"] = "REJECTED_CANDIDATES_PRESENT" if report["candidate_selection_failures"] else "NO_CORE_ACCURACY_FAILURES"
    if a.clock_seconds:
        clock = a.output / ("dsp-clock.exe" if os.name == "nt" else "dsp-clock")
        run(cc+flags+[str(x) for x in SOURCES]+[str(HERE/"dsp_clock_lab.c"),"-lm","-o",str(clock)], a.output/"build-clock.log")
        report["clock"] = [json.loads(line) for line in run([clock, str(a.clock_seconds)],a.output/"clock.jsonl").splitlines()]
        report["clock_sha256"] = digest(clock)
    if a.audio:
        if a.sanitize:
            raise ValueError("Run audio probing in a separate unsanitized process; sanitizer core has already run.")
        shared = a.output / ("widac-dsp.dll" if os.name == "nt" else "libwidac-dsp.so")
        run(cc+flags+["-shared"]+([] if os.name=="nt" else ["-fPIC"])+[str(x) for x in SOURCES]+
            [str(HERE/"dsp_probe.c"),"-lm","-o",str(shared)],a.output/"build-probe.log")
        run([sys.executable,HERE/"dsp_quality.py","--library",shared,"--output",a.output/"audio"]+
            (["--require-speech"] if a.require_speech else []),a.output/"quality.log")
        report["quality"] = json.loads((a.output/"audio"/"quality.json").read_text(encoding="utf-8"))
        report["probe_sha256"] = digest(shared)
    tracked = list(SOURCES)+list(PROTOCOL.glob("widac_*clock.h"))+[PROTOCOL/"widac_frame_ring.h",
        PROTOCOL/"widac_resampler.h",PROTOCOL/"widac_audio_recovery.h",PROTOCOL/"widac_clock_candidate.h"]+list(HERE.glob("dsp_*"))
    report["source_sha256"] = {str(x.relative_to(HERE.parent)):digest(x) for x in sorted(set(tracked)) if x.is_file()}
    for key, rev in [("git_commit", "HEAD"), ("git_tree", "HEAD^{tree}")]:
        try:
            identity = subprocess.run(["git", "rev-parse", rev], cwd=HERE, capture_output=True, text=True)
            report[key] = identity.stdout.strip() if identity.returncode == 0 else None
        except OSError:
            report[key] = None
    # Bounded structured log evidence remains accessible when artifact readers
    # are offline. Full waveforms and receipts remain in the artifact.
    for row in rows:
        print("WIDAC_DSP_CORE_RESULT " + json.dumps(row, separators=(",", ":")))
    for row in report.get("clock", []):
        print("WIDAC_DSP_CLOCK_RESULT " + json.dumps(row, separators=(",", ":")))
    for row in report.get("quality", {}).get("spectral", []):
        print("WIDAC_DSP_SPECTRAL_RESULT " + json.dumps(row, separators=(",", ":")))
    for row in report.get("quality", {}).get("auditions", []):
        if row.get("kind") == "recovery_audition":
            print("WIDAC_DSP_RECOVERY_RESULT " + json.dumps(row, separators=(",", ":")))
    if "quality" in report:
        print("WIDAC_DSP_SPEECH_RESULT " + json.dumps(report["quality"]["speech"], separators=(",", ":")))
    print("WIDAC_DSP_SELECTION_RESULT " + json.dumps({"status": report["candidate_selection_status"],
        "failed_goals": report["candidate_selection_failures"], "scope": "experimental_accuracy_goals_only"}, separators=(",", ":")))
    (a.output/"summary.json").write_text(json.dumps(report,indent=2)+"\n",encoding="utf-8")
    print(json.dumps({"status":"PASS","summary":str(a.output/"summary.json"),"physical":"NOT_RUN","scope":"execution_and_accounting_not_strict_continuity","failed_candidate_goals":len(report["candidate_selection_failures"])}))
if __name__ == "__main__":
    main()

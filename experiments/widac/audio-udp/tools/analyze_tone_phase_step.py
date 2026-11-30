#!/usr/bin/env python3
"""Compare phase immediately around a known frame-position jump in PCM captures."""

from __future__ import annotations

import argparse
import hashlib
import json
import platform
import wave
from pathlib import Path

import numpy as np


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def phase_step(
    path: Path,
    label: str,
    event_frame: int,
    gap_frames: int,
    frequency_hz: float,
    window_ms: float,
    search_hz: float,
    step_hz: float,
) -> dict:
    with wave.open(str(path), "rb") as recording:
        if (
            recording.getcomptype() != "NONE"
            or recording.getsampwidth() != 2
            or recording.getnchannels() != 2
        ):
            raise ValueError(f"{path} must be uncompressed stereo PCM16")
        sample_rate = recording.getframerate()
        pcm = np.frombuffer(recording.readframes(recording.getnframes()), dtype="<i2")
    if pcm.size % 2:
        raise ValueError(f"{path} has an incomplete stereo frame")

    channel = pcm.reshape(-1, 2)[:, 0].astype(np.float64)
    frames = round(sample_rate * window_ms / 1000.0)
    if event_frame < frames or event_frame + frames > channel.size:
        raise ValueError(f"{path} does not contain both phase windows around frame {event_frame}")

    pre_start = event_frame - frames
    post_end = event_frame + frames
    pre_samples = channel[pre_start:event_frame]
    post_samples = channel[event_frame:post_end]
    pre_positions = np.arange(pre_start, event_frame, dtype=np.float64)
    post_positions = np.arange(event_frame, post_end, dtype=np.float64)
    frequencies = np.arange(
        frequency_hz - search_hz,
        frequency_hz + search_hz + step_hz * 0.5,
        step_hz,
        dtype=np.float64,
    )

    best_score = -1.0
    best_frequency = 0.0
    best_pre = 0j
    best_post = 0j
    for candidate in frequencies:
        pre_rotator = np.exp(-2j * np.pi * candidate * pre_positions / sample_rate)
        post_rotator = np.exp(-2j * np.pi * candidate * post_positions / sample_rate)
        pre = np.dot(pre_samples, pre_rotator)
        post = np.dot(post_samples, post_rotator)
        score = abs(pre) + abs(post)
        if score > best_score:
            best_score = score
            best_frequency = float(candidate)
            best_pre = pre
            best_post = post

    observed = float(np.angle(best_post * np.conj(best_pre)))
    expected = float(np.angle(np.exp(2j * np.pi * best_frequency * gap_frames / sample_rate)))
    error = float(np.angle(np.exp(1j * (observed - expected))))
    return {
        "label": label,
        "waveFile": path.name,
        "waveSha256": sha256(path),
        "sampleRate": sample_rate,
        "eventSampleFrame": event_frame,
        "windowFrames": frames,
        "frequencyFitHz": round(best_frequency, 6),
        "observedPhaseStepDegrees": round(float(np.degrees(observed)), 4),
        "expectedPhaseStepForGapDegrees": round(float(np.degrees(expected)), 4),
        "differenceFromGapPredictionDegrees": round(float(np.degrees(error)), 4),
    }


def parse_wav(value: str) -> tuple[str, Path]:
    label, separator, filename = value.partition("=")
    if not separator or not label or not filename:
        raise argparse.ArgumentTypeError("--wav must be LABEL=PATH")
    return label, Path(filename)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--wav", action="append", type=parse_wav, required=True)
    parser.add_argument("--event-frame", type=int, required=True)
    parser.add_argument("--gap-frames", type=int, default=480)
    parser.add_argument("--frequency", type=float, default=997.0)
    parser.add_argument("--window-ms", type=float, default=100.0)
    parser.add_argument("--search-hz", type=float, default=2.0)
    parser.add_argument("--step-hz", type=float, default=0.002)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()

    report = {
        "schema": "widac-tone-phase-step-analysis-v1",
        "evidenceClass": "HOST-ANALYSIS",
        "method": (
            "For each PCM16 stereo WAV, fit one common sinusoid frequency to adjacent left-channel windows "
            "before and after the supplied sample frame, then compare their complex phase. The expected "
            "phase is the wrapped phase advance for gap-frames at the fitted frequency. This is a diagnostic "
            "cross-check, not a sample-exact continuity oracle."
        ),
        "numpyVersion": np.__version__,
        "pythonVersion": platform.python_version(),
        "parameters": {
            "frequencyHzCenter": args.frequency,
            "searchHz": args.search_hz,
            "frequencyStepHz": args.step_hz,
            "windowMsEachSide": args.window_ms,
            "eventSampleFrame": args.event_frame,
            "candidateGapFrames": args.gap_frames,
        },
        "captures": [
            phase_step(
                path,
                label,
                args.event_frame,
                args.gap_frames,
                args.frequency,
                args.window_ms,
                args.search_hz,
                args.step_hz,
            )
            for label, path in args.wav
        ],
        "interpretationLimitations": [
            "The tone is periodic; phase is corroborative evidence, not unique sample indexing.",
            "ASRC and independent USB clocks can move phase gradually; the adjacent windows share one best-fit frequency.",
            "A phase step matching the position gap supports a real PCM discontinuity but does not identify whether firmware, USB transport, or Windows capture caused it.",
        ],
    }
    encoded = json.dumps(report, indent=2) + "\n"
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(encoded, encoding="utf-8")
    else:
        print(encoded, end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Analyze shared-mode PCM16 or IEEE-float stereo WiDAC tone captures."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import struct
from pathlib import Path

import numpy as np


def read_wave(path: Path) -> tuple[np.ndarray, int, int, str]:
    payload = path.read_bytes()
    if len(payload) < 12 or payload[:4] != b"RIFF" or payload[8:12] != b"WAVE":
        raise ValueError("Input must be a RIFF/WAVE file.")

    format_tag = channels = sample_rate = block_align = bits_per_sample = None
    sample_data = None
    offset = 12
    while offset + 8 <= len(payload):
        chunk_id = payload[offset : offset + 4]
        chunk_size = struct.unpack_from("<I", payload, offset + 4)[0]
        start = offset + 8
        end = start + chunk_size
        if end > len(payload):
            raise ValueError(f"Truncated {chunk_id!r} chunk.")
        chunk = payload[start:end]
        if chunk_id == b"fmt ":
            if chunk_size < 16:
                raise ValueError("WAVE fmt chunk is too short.")
            format_tag, channels, sample_rate, _, block_align, bits_per_sample = struct.unpack_from(
                "<HHIIHH", chunk
            )
            if format_tag == 0xFFFE:
                if chunk_size < 40:
                    raise ValueError("WAVE extensible fmt chunk is too short.")
                format_tag = struct.unpack_from("<I", chunk, 24)[0]
        elif chunk_id == b"data":
            sample_data = chunk
        offset = end + (chunk_size & 1)

    if None in (format_tag, channels, sample_rate, block_align, bits_per_sample) or sample_data is None:
        raise ValueError("WAVE must contain fmt and data chunks.")
    if channels != 2 or sample_rate != 48000 or block_align * 8 != channels * bits_per_sample:
        raise ValueError("Expected 48 kHz stereo with tightly packed samples.")
    if format_tag == 1 and bits_per_sample == 16:
        samples = np.frombuffer(sample_data, dtype="<i2").astype(np.float64) / 32768.0
        encoding = "PCM16"
    elif format_tag == 3 and bits_per_sample == 32:
        samples = np.frombuffer(sample_data, dtype="<f4").astype(np.float64)
        encoding = "IEEE_FLOAT32"
    else:
        raise ValueError(f"Unsupported WAVE encoding tag={format_tag}, bits={bits_per_sample}.")
    if samples.size % 2:
        raise ValueError("The WAVE data ends in a partial stereo frame.")
    return samples.reshape(-1, 2), sample_rate, bits_per_sample, encoding


def analyze(path: Path, frequency: float, skip_seconds: float) -> dict:
    samples, sample_rate, bits_per_sample, encoding = read_wave(path)
    frames = samples.shape[0]
    skipped = round(skip_seconds * sample_rate)
    if frames - skipped < sample_rate:
        raise ValueError("At least one analyzed second is required after startup exclusion.")
    active = samples[skipped:]
    tone_window_frames = round(sample_rate * 0.250)
    rms_window_frames = round(sample_rate * 0.020)
    # Analyze channels independently. Averaging first can hide an inverted or
    # misrouted stereo path by cancelling equal-amplitude, opposite-phase audio.
    positions = np.arange(tone_window_frames, dtype=np.float64) / sample_rate
    candidates = np.arange(frequency - 2.0, frequency + 2.0001, 0.5)
    cosine_bank = np.cos(2.0 * np.pi * candidates[:, None] * positions[None, :])
    sine_bank = np.sin(2.0 * np.pi * candidates[:, None] * positions[None, :])
    channel_results = []
    for channel_index in range(2):
        channel = active[:, channel_index]
        tone_windows: list[float] = []
        estimated_frequencies: list[float] = []
        for start in range(0, len(channel) - tone_window_frames + 1, tone_window_frames):
            window = channel[start : start + tone_window_frames]
            window = window - window.mean()
            cosines = cosine_bank @ window
            sines = sine_bank @ window
            candidate_rms = np.sqrt(2.0 * (cosines * cosines + sines * sines)) / tone_window_frames
            best_index = int(np.argmax(candidate_rms))
            tone_windows.append(float(candidate_rms[best_index]))
            estimated_frequencies.append(float(candidates[best_index]))

        usable_rms_frames = len(channel) // rms_window_frames * rms_window_frames
        rms_matrix = channel[:usable_rms_frames].reshape(-1, rms_window_frames)
        rms_windows = np.sqrt(np.mean(np.square(rms_matrix), axis=1)) if usable_rms_frames else np.array([])
        tone_rms = float(np.sqrt(np.mean(np.square(tone_windows)))) if tone_windows else 0.0
        total_rms = float(np.sqrt(np.mean(np.square(channel))))
        median_rms = float(np.median(rms_windows)) if rms_windows.size else 0.0
        attenuated = int(np.count_nonzero(rms_windows < median_rms * 0.92)) if median_rms else 0
        median_frequency = float(np.median(estimated_frequencies)) if estimated_frequencies else 0.0
        channel_peak = float(np.max(np.abs(channel)))
        channel_clipping = int(np.count_nonzero(
            np.abs(channel) >= (1.0 if encoding == "IEEE_FLOAT32" else 32760 / 32768)
        ))
        tone_ratio = tone_rms / total_rms if total_rms else 0.0
        channel_pass = (
            tone_rms >= 50 / 32768
            and tone_ratio >= 0.8
            and channel_clipping == 0
            and attenuated == 0
            and abs(median_frequency - frequency) <= 1.5
        )
        channel_results.append({
            "channel": channel_index + 1,
            "outcome": "PASS" if channel_pass else "FAIL",
            "toneRmsNormalized": tone_rms,
            "totalRmsNormalized": total_rms,
            "toneToTotalRmsRatio": tone_ratio,
            "medianEstimatedFrequencyHz": median_frequency,
            "minimumToneRmsNormalized": min(tone_windows, default=0.0),
            "median20msRmsNormalized": median_rms,
            "minimum20msRmsNormalized": float(np.min(rms_windows)) if rms_windows.size else 0.0,
            "attenuated20msWindows": attenuated,
            "peakNormalized": channel_peak,
            "clippingSamples": channel_clipping,
        })
    centered_left = active[:, 0] - np.mean(active[:, 0])
    centered_right = active[:, 1] - np.mean(active[:, 1])
    denominator = float(np.sqrt(np.dot(centered_left, centered_left) * np.dot(centered_right, centered_right)))
    channel_correlation = float(np.dot(centered_left, centered_right) / denominator) if denominator else 0.0
    peak = float(np.max(np.abs(active)))
    clipping = sum(result["clippingSamples"] for result in channel_results)
    pass_result = all(result["outcome"] == "PASS" for result in channel_results) and channel_correlation >= 0.95
    return {
        "schema": "widac-shared-tone-analysis-v2",
        "evidenceClass": "HOST-ANALYSIS",
        "outcome": "PASS" if pass_result else "FAIL",
        "input": path.name,
        "inputSha256": hashlib.sha256(path.read_bytes()).hexdigest(),
        "encoding": encoding,
        "bitsPerSample": bits_per_sample,
        "sampleRate": sample_rate,
        "channels": 2,
        "capturedFrames": frames,
        "analyzedFrames": int(active.shape[0]),
        "skippedFrames": skipped,
        "durationSeconds": frames / sample_rate,
        "frequencyHz": frequency,
        "channelsAnalysis": channel_results,
        "leftRightCorrelation": channel_correlation,
        "peakNormalized": peak,
        "clippingSamples": clipping,
        "criteria": "For each channel after fixed startup exclusion: requested-tone projection RMS >= 50/32768 full scale, tone-to-total RMS >= 0.8, no 20 ms RMS window below 92% of that channel's median, no clipped samples, and median estimated tone within 1.5 Hz. For this identical-stereo diagnostic, left/right correlation must be >= 0.95. This is not a continuity or sample-identity oracle.",
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--wav", required=True, type=Path)
    parser.add_argument("--frequency", type=float, default=997.0)
    parser.add_argument("--skip-seconds", type=float, default=0.1)
    args = parser.parse_args()
    try:
        result = analyze(args.wav, args.frequency, args.skip_seconds)
    except (OSError, ValueError) as error:
        print(json.dumps({"schema": "widac-shared-tone-analysis-v1", "outcome": "FAIL", "error": str(error)}, indent=2))
        return 3
    print(json.dumps(result, indent=2))
    return 0 if result["outcome"] == "PASS" else 4


if __name__ == "__main__":
    raise SystemExit(main())

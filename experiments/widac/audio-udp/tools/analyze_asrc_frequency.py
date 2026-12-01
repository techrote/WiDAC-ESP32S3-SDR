#!/usr/bin/env python3
"""Correlate captured tone-rate changes with source and receiver ASRC telemetry.

This is a diagnostic analysis of existing host PCM and HID evidence. It is not a
continuity oracle, a latency measurement, or a USB delivery qualification.
"""

from __future__ import annotations

import argparse
import datetime as dt
import json
import wave
from pathlib import Path
from typing import Any

import numpy as np


def load_hid(path: Path) -> list[tuple[dt.datetime, float, int | None]]:
    samples: list[tuple[dt.datetime, float, int | None]] = []
    for raw in path.read_text(encoding="utf-8-sig").splitlines():
        try:
            row = json.loads(raw)
            observed = dt.datetime.fromisoformat(row["observedUtc"])
            ppm = float(row["audioAsrcCorrectionPpm"])
            ring = row.get("audioRingFrames")
        except (ValueError, KeyError, TypeError, json.JSONDecodeError):
            continue
        samples.append((observed, ppm, None if ring is None else int(ring)))
    return samples


def load_tone_windows(
    wav_path: Path,
    stream_started: dt.datetime,
    expected_hz: float,
    window_seconds: float,
    skip_seconds: float,
) -> list[dict[str, Any]]:
    with wave.open(str(wav_path), "rb") as recording:
        if (
            recording.getcomptype() != "NONE"
            or recording.getsampwidth() != 2
            or recording.getnchannels() != 2
        ):
            raise ValueError(f"{wav_path} must be uncompressed stereo PCM16")
        rate = recording.getframerate()
        if rate != 48_000:
            raise ValueError(f"{wav_path} sample rate is {rate}; expected 48000")
        pcm = np.frombuffer(recording.readframes(recording.getnframes()), dtype="<i2")
    if pcm.size % 2:
        raise ValueError(f"{wav_path} contains a partial stereo frame")

    stereo = pcm.reshape(-1, 2).astype(np.float64)
    frames = round(rate * window_seconds)
    fft_size = 1 << (max(frames * 8, 131_072) - 1).bit_length()
    window = np.hanning(frames)
    frequencies = np.fft.rfftfreq(fft_size, 1.0 / rate)
    search = np.flatnonzero(
        (frequencies >= expected_hz - 6.0) & (frequencies <= expected_hz + 6.0)
    )
    if search.size < 3:
        raise ValueError("Frequency search range is too small")

    result: list[dict[str, Any]] = []
    first_start = round(skip_seconds * rate)
    for start in range(first_start, len(stereo) - frames + 1, frames):
        block = stereo[start : start + frames]
        # Sum channel magnitudes so stereo phase differences cannot cancel.
        spectrum = sum(
            np.abs(np.fft.rfft(block[:, channel] * window, fft_size))
            for channel in range(2)
        )
        peak = int(search[np.argmax(spectrum[search])])
        if peak <= 0 or peak >= spectrum.size - 1:
            continue
        left, center, right = np.log(spectrum[peak - 1 : peak + 2] + 1e-30)
        denominator = left - 2.0 * center + right
        fraction = 0.0 if denominator == 0 else 0.5 * (left - right) / denominator
        estimated = (peak + fraction) * rate / fft_size
        midpoint = start + frames / 2
        result.append(
            {
                "frameStart": start,
                "timeUtc": stream_started
                + dt.timedelta(seconds=midpoint / rate),
                "frequencyHz": float(estimated),
                "offsetPpm": (float(estimated) / expected_hz - 1.0) * 1_000_000.0,
            }
        )
    return result


def nearest_hid(
    window: dict[str, Any],
    samples: list[tuple[dt.datetime, float, int | None]],
    lag_seconds: float,
    maximum_distance_seconds: float,
) -> tuple[dt.datetime, float, int | None] | None:
    target = window["timeUtc"] + dt.timedelta(seconds=lag_seconds)
    nearest = min(samples, key=lambda row: abs((row[0] - target).total_seconds()), default=None)
    if nearest is None or abs((nearest[0] - target).total_seconds()) > maximum_distance_seconds:
        return None
    return nearest


def combined_ppm(source_ppm: float, sink_ppm: float) -> float:
    return ((1.0 + source_ppm / 1_000_000.0) * (1.0 + sink_ppm / 1_000_000.0) - 1.0) * 1_000_000.0


def pearson(left: list[float], right: list[float]) -> float | None:
    if len(left) < 3:
        return None
    x = np.asarray(left, dtype=np.float64)
    y = np.asarray(right, dtype=np.float64)
    if np.std(x) == 0 or np.std(y) == 0:
        return None
    return float(np.corrcoef(x, y)[0, 1])


def analyze(series_path: Path, expected_hz: float, window_ms: float, skip_ms: float) -> dict[str, Any]:
    summary = json.loads(series_path.read_text(encoding="utf-8-sig"))
    root = series_path.parent
    captures = []
    all_windows: list[dict[str, Any]] = []

    for trial in summary.get("trials", []):
        directory = root / trial.get("evidenceDirectory", "")
        receipt_path = directory / "sink-capture.receipt.json"
        source_hid_path = directory / "source-hid.jsonl"
        sink_hid_path = directory / "sink-hid.jsonl"
        wav_path = directory / "sink-capture.wav"
        if not all(path.is_file() for path in (receipt_path, source_hid_path, sink_hid_path, wav_path)):
            continue
        receipt = json.loads(receipt_path.read_text(encoding="utf-8-sig"))
        started = dt.datetime.fromisoformat(receipt["streamStartedUtc"])
        source_hid = load_hid(source_hid_path)
        sink_hid = load_hid(sink_hid_path)
        windows = load_tone_windows(
            wav_path, started, expected_hz, window_ms / 1000.0, skip_ms / 1000.0
        )
        captures.append(
            {
                "capture": trial.get("evidenceDirectory"),
                "toneWindows": windows,
                "medianToneHz": float(np.median([row["frequencyHz"] for row in windows]))
                if windows
                else None,
                "medianToneOffsetPpm": float(np.median([row["offsetPpm"] for row in windows]))
                if windows
                else None,
                "medianSourceAsrcCorrectionPpm": float(np.median([row[1] for row in source_hid]))
                if source_hid
                else None,
                "medianSinkAsrcCorrectionPpm": float(np.median([row[1] for row in sink_hid]))
                if sink_hid
                else None,
                "medianSinkRingFrames": float(np.median([row[2] for row in sink_hid if row[2] is not None]))
                if any(row[2] is not None for row in sink_hid)
                else None,
                "audioWindows": len(windows),
                "sourceHidSamples": len(source_hid),
                "sinkHidSamples": len(sink_hid),
            }
        )
        all_windows.extend(
            {
                **row,
                "capture": trial.get("evidenceDirectory"),
                "sourceHid": source_hid,
                "sinkHid": sink_hid,
            }
            for row in windows
        )

    peak: dict[str, Any] = {"correlation": None}
    lag_curve: list[dict[str, Any]] = []
    for lag_ms in range(-300, 301, 10):
        pairs: list[tuple[dict[str, Any], float, float]] = []
        for window in all_windows:
            source = nearest_hid(window, window["sourceHid"], lag_ms / 1000.0, 0.12)
            sink = nearest_hid(window, window["sinkHid"], lag_ms / 1000.0, 0.12)
            if source is not None and sink is not None:
                pairs.append((window, source[1], sink[1]))
        frequency_offsets = [row[0]["offsetPpm"] for row in pairs]
        corrections = [combined_ppm(row[1], row[2]) for row in pairs]
        correlation = pearson(frequency_offsets, corrections)
        lag_curve.append({"lagMs": lag_ms, "correlation": correlation, "pairedWindows": len(pairs)})
        if correlation is not None and (
            peak["correlation"] is None or abs(correlation) > abs(peak["correlation"])
        ):
            peak = {"lagMs": lag_ms, "correlation": correlation, "pairedWindows": len(pairs)}

    zero_pairs: list[tuple[dict[str, Any], float, float]] = []
    for window in all_windows:
        source = nearest_hid(window, window["sourceHid"], 0.0, 0.12)
        sink = nearest_hid(window, window["sinkHid"], 0.0, 0.12)
        if source is not None and sink is not None:
            zero_pairs.append((window, source[1], sink[1]))
    zero_offsets = [row[0]["offsetPpm"] for row in zero_pairs]
    zero_corrections = [combined_ppm(row[1], row[2]) for row in zero_pairs]
    zero_correlation = pearson(zero_offsets, zero_corrections)
    if len(zero_pairs) >= 3:
        zero_slope, zero_intercept = np.polyfit(zero_corrections, zero_offsets, 1)
        zero_result = {
            "correlation": zero_correlation,
            "frequencyOffsetPpmPerCombinedAsrcPpm": float(zero_slope),
            "interceptPpm": float(zero_intercept),
            "pairedWindows": len(zero_pairs),
            "timestampRule": "Pair audio-window midpoint with the nearest Source and Sink HID samples on host UTC with zero added lag; this is approximate association, not calibrated synchronization.",
            "combinedCorrectionFormula": "(1 + sourcePpm/1e6) * (1 + sinkPpm/1e6) - 1",
            "medianAbsolutePredictionErrorHz": float(
                np.median(
                    [
                        abs(
                            row[0]["frequencyHz"]
                            - expected_hz * (1.0 + combined_ppm(row[1], row[2]) / 1_000_000.0)
                        )
                        for row in zero_pairs
                    ]
                )
            ),
            "maximumAbsolutePredictionErrorHz": float(
                max(
                    abs(
                        row[0]["frequencyHz"]
                        - expected_hz * (1.0 + combined_ppm(row[1], row[2]) / 1_000_000.0)
                    )
                    for row in zero_pairs
                )
            ),
        }
    else:
        zero_result = {"correlation": zero_correlation, "pairedWindows": len(zero_pairs)}
    near_peak = [
        row["lagMs"]
        for row in lag_curve
        if row["correlation"] is not None
        and peak["correlation"] is not None
        and abs(row["correlation"]) >= abs(peak["correlation"]) - 0.01
    ]

    per_capture = []
    if peak["correlation"] is not None:
        for capture in captures:
            matching = [row for row in all_windows if row["capture"] == capture["capture"]]
            pairs = []
            for window in matching:
                source = nearest_hid(window, window["sourceHid"], 0.0, 0.12)
                sink = nearest_hid(window, window["sinkHid"], 0.0, 0.12)
                if source is not None and sink is not None:
                    pairs.append((window, source[1], sink[1]))
            offsets = [row[0]["offsetPpm"] for row in pairs]
            corrections = [combined_ppm(row[1], row[2]) for row in pairs]
            predicted_hz = [expected_hz * (1.0 + ppm / 1_000_000.0) for ppm in corrections]
            per_capture.append(
                {
                    "capture": capture["capture"],
                    "correlationAtZeroLag": pearson(offsets, corrections),
                    "pairedWindows": len(pairs),
                    "medianPredictedToneHz": float(np.median(predicted_hz)) if predicted_hz else None,
                    "medianMeasuredMinusPredictedHz": float(
                        np.median(
                            [pair[0]["frequencyHz"] - predicted for pair, predicted in zip(pairs, predicted_hz)]
                        )
                    )
                    if predicted_hz
                    else None,
                }
            )

    return {
        "schema": "widac-asrc-tone-correlation-v1",
        "evidenceClass": "HOST-ANALYSIS",
        "outcome": "DIAGNOSTIC-ONLY",
        "expectedToneHz": expected_hz,
        "frequencyWindowMs": window_ms,
        "startupSkipMs": skip_ms,
        "seriesSummary": series_path.name,
        "lagSearchMs": {"start": -300, "end": 300, "step": 10},
        "associationAtZeroLag": zero_result,
        "peakCorrelationOverLagSearch": {
            **peak,
            "nearPeakCorrelationWithin01RangeMs": [min(near_peak), max(near_peak)] if near_peak else None,
            "interpretation": "A broad near-peak range means the host timestamps cannot localize an offset; do not interpret peak lag as latency.",
        },
        "correlationByLag": lag_curve,
        "perCaptureCorrelationAtZeroLag": per_capture,
        "captures": [
            {
                key: value
                for key, value in capture.items()
                if key not in ("toneWindows", "sourceHidSamples", "sinkHidSamples")
            }
            for capture in captures
        ],
        "interpretationLimitations": [
            "Both source and sink ASRC ratios scale tone frequency; this analysis estimates association, not source-sample identity.",
            "HID and WASAPI timestamps share the host wall clock but their timing offset is not calibrated.",
            "The analysis does not distinguish oscillator drift, asynchronous host endpoint clocks, or ASRC control-loop bias.",
            "This analysis does not establish packet, sample, or USB continuity.",
        ],
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("series_summary", type=Path)
    parser.add_argument("--expected-frequency", type=float, required=True)
    parser.add_argument("--window-ms", type=float, default=250.0)
    parser.add_argument("--skip-start-ms", type=float, default=100.0)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    report = analyze(args.series_summary, args.expected_frequency, args.window_ms, args.skip_start_ms)
    encoded = json.dumps(report, indent=2) + "\n"
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(encoded, encoding="utf-8")
    else:
        print(encoded, end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

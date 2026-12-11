#!/usr/bin/env python3
"""Offline WiDAC recording comparison. Never opens an audio, HID or serial device.
Preserves original receipts and all startup samples. Alignment is not a loss oracle.
"""
from __future__ import annotations
import argparse
import hashlib
import html
import json
import math
import struct
import sys
from pathlib import Path
import numpy as np

FS = 48000


def file_hash(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for b in iter(lambda: f.read(1024 * 1024), b""):
            h.update(b)
    return h.hexdigest()


def read_json(path):
    v = json.loads(Path(path).read_text(encoding="utf-8-sig"))
    if not isinstance(v, dict):
        raise ValueError("Expected a JSON object")
    return v


def pcm_wave(path):
    """Validate then memory-map tightly packed PCM16 stereo 48 kHz."""
    path = Path(path)
    size, fmt, data = path.stat().st_size, None, None
    with path.open("rb") as f:
        head = f.read(12)
        if len(head) != 12 or head[:4] != b"RIFF" or head[8:] != b"WAVE":
            raise ValueError("Expected RIFF/WAVE")
        limit = struct.unpack_from("<I", head, 4)[0] + 8
        if limit != size:
            raise ValueError("RIFF length differs from file length")
        pos = 12
        while pos < limit:
            if pos + 8 > limit:
                raise ValueError("Incomplete RIFF chunk header")
            f.seek(pos)
            name, length = struct.unpack("<4sI", f.read(8))
            start = pos + 8
            if start + length + (length & 1) > limit:
                raise ValueError("Truncated RIFF chunk")
            if name == b"fmt ":
                if fmt is not None or not 16 <= length <= 4096:
                    raise ValueError("Duplicate or invalid format chunk")
                fmt = f.read(length)
            elif name == b"data":
                if data is not None:
                    raise ValueError("Multiple data chunks are ambiguous")
                data = (start, length)
            pos = start + length + (length & 1)
    if fmt is None or data is None:
        raise ValueError("Missing format or data")
    tag, channels, rate, byte_rate, align, bits = struct.unpack_from("<HHIIHH", fmt)
    if tag == 0xFFFE:
        if (len(fmt) < 40 or struct.unpack_from("<H", fmt, 16)[0] < 22
                or struct.unpack_from("<H", fmt, 18)[0] != 16
                or fmt[24:40] != bytes.fromhex("0100000000001000800000aa00389b71")):
            raise ValueError("Invalid extensible PCM16 format")
        tag = 1
    if (tag, channels, rate, byte_rate, align, bits) != (1, 2, FS, FS * 4, 4, 16):
        raise ValueError("Requires PCM16 stereo 48 kHz; convert explicitly and preserve original")
    if not data[1] or data[1] % 4:
        raise ValueError("Empty capture or partial stereo frame")
    return np.memmap(path, dtype="<i2", mode="r", offset=data[0], shape=(data[1] // 4, 2))


def distribution(values):
    a = np.asarray(values, dtype=float)
    keys = ("minimum", "median", "p95", "p99", "maximum")
    if not a.size:
        return {"count": 0, **dict.fromkeys(keys)}
    if not np.all(np.isfinite(a)):
        raise ValueError("Nonfinite metric")
    return {"count": len(a), **dict(zip(keys, map(float, np.quantile(a, [0, .5, .95, .99, 1]))))}


def zero_runs(mask, offset=0):
    edges = np.flatnonzero(np.diff(np.concatenate(([False], mask, [False])).astype(np.int8)))
    return [(int(a) + offset, int(b - a)) for a, b in edges.reshape(-1, 2)]


def waveform_metrics(samples):
    n = len(samples)
    rms = [[], []]
    peak, clips = np.zeros(2, dtype=np.int64), np.zeros(2, dtype=np.int64)
    sums, squares, products = np.zeros(2), np.zeros(2), 0.
    zero_count = run_count = longest = carry = 0
    previous = first_nonzero = None
    step_hist = np.zeros(65536, dtype=np.uint64)
    largest = {}
    for start in range(0, n, FS * 10):
        x = np.asarray(samples[start:start + FS * 10], dtype=np.int32)
        absolute = np.abs(x)
        peak = np.maximum(peak, absolute.max(axis=0))
        clips += (absolute >= 32767).sum(axis=0)
        xf = x.astype(float)
        sums += xf.sum(axis=0)
        squares += (xf * xf).sum(axis=0)
        products += float((xf[:, 0] * xf[:, 1]).sum())
        usable = len(x) // 480 * 480
        if usable:
            r = np.sqrt(np.mean(xf[:usable].reshape(-1, 480, 2) ** 2, axis=1)) / 32768
            for c in range(2):
                rms[c].extend(r[:, c].tolist())
        zeros = np.all(x == 0, axis=1)
        zero_count += int(zeros.sum())
        nz = np.flatnonzero(~zeros)
        if first_nonzero is None and len(nz):
            first_nonzero = start + int(nz[0])
        local = zero_runs(zeros, start)
        if carry and local and local[0][0] == start:
            a, length = local[0]
            local[0] = (a - carry, length + carry)
            largest.pop(a - carry, None)
            run_count -= 1
        run_count += len(local)
        for a, length in local:
            longest = max(longest, length)
            if length >= 48:
                largest[a] = length
        largest = dict(sorted(largest.items(), key=lambda v: (-v[1], v[0]))[:32])
        carry = local[-1][1] if local and sum(local[-1]) == start + len(x) else 0
        steps = np.abs(np.diff(x, axis=0))
        if previous is not None:
            steps = np.concatenate((np.abs(x[0] - previous)[None, :], steps))
        step_hist += np.bincount(steps.ravel(), minlength=65536).astype(np.uint64)
        previous = x[-1]
    covariance = products - sums[0] * sums[1] / n
    var = squares - sums * sums / n
    corr = float(covariance / math.sqrt(var[0] * var[1])) if np.all(var > 0) else None
    count, cumulative = int(step_hist.sum()), np.cumsum(step_hist)
    steps = {str(q): int(np.searchsorted(cumulative, max(1, math.ceil(count * q / 100)))) if count else None
             for q in (50, 95, 99, 100)}
    return {
        "frames": n, "seconds": n / FS, "sample_rate": FS, "channels": 2,
        "leading_exact_zero_frames": n if first_nonzero is None else first_nonzero,
        "first_nonzero_ms": None if first_nonzero is None else first_nonzero / 48,
        "first_10ms_exactly_silent": bool(n >= 480 and np.all(samples[:480] == 0)),
        "first_10ms_complete": n >= 480, "exact_zero_frames": zero_count,
        "zero_run_count": run_count, "longest_zero_run_frames": longest,
        "largest_zero_runs_at_least_1ms": [{"start_frame": a, "frames": b} for a, b in largest.items()],
        "peak_lsb": peak.tolist(), "near_full_scale_samples": clips.tolist(),
        "rms_normalized": (np.sqrt(squares / n) / 32768).tolist(), "dc_lsb": (sums / n).tolist(),
        "rms_10ms": [distribution(v) for v in rms], "stereo_correlation": corr,
        "adjacent_sample_step_lsb_percentiles": steps,
        "interpretation": "Full window, no startup exclusion. Exact silence and sample steps are waveform observations, not source-loss evidence."
    }


def tone_metrics(samples, frequency):
    if not math.isfinite(frequency) or not 20 <= frequency <= 20000:
        raise ValueError("Tone must be 20..20000 Hz")
    size, rows = 12000, []
    t = np.arange(size) / FS
    bank = frequency + np.linspace(-3, 3, 61)
    vectors = np.exp(-2j * np.pi * bank[:, None] * t)
    # Rank the coarse bank by least-squares explained energy. Raw complex
    # correlation is biased when the finite-window real sine/cosine/DC basis
    # is not orthogonal, particularly near the lower supported frequencies.
    # The imaginary basis is negative sine; that sign does not change the fit.
    real, imag = vectors.real, vectors.imag
    gram = np.empty((len(bank), 3, 3))
    gram[:, 0, 0] = np.einsum("fi,fi->f", real, real)
    gram[:, 1, 1] = np.einsum("fi,fi->f", imag, imag)
    gram[:, 0, 1] = gram[:, 1, 0] = np.einsum("fi,fi->f", real, imag)
    gram[:, 0, 2] = gram[:, 2, 0] = real.sum(axis=1)
    gram[:, 1, 2] = gram[:, 2, 1] = imag.sum(axis=1)
    gram[:, 2, 2] = size
    golden = (math.sqrt(5)-1)/2
    for start in range(0, len(samples) - size + 1, size):
        x = np.asarray(samples[start:start + size], dtype=float) / 32768
        x -= x.mean(axis=0)
        correlation = vectors @ x
        rhs = np.empty((len(bank), 3, x.shape[1]))
        rhs[:, 0, :], rhs[:, 1, :] = correlation.real, correlation.imag
        rhs[:, 2, :] = x.sum(axis=0)
        coarse_coef = np.linalg.solve(gram, rhs)
        # Total input energy is constant across the bank, so maximizing the
        # explained part exactly minimizes the coarse least-squares residual.
        peaks = np.argmax(np.einsum("fkc,fkc->fc", rhs, coarse_coef), axis=0)
        channels = []
        for c, best in enumerate(peaks):
            if not np.any(x[:, c]):
                channels.append({"frequency_hz": None, "tone_rms": 0., "residual_rms": 0.,
                                 "residual_to_tone_db": None, "search_boundary": False,
                                 "frequency_estimation_status": "SILENT_WINDOW"})
                continue
            def fit(freq):
                basis = np.column_stack((np.cos(2*np.pi*freq*t), np.sin(2*np.pi*freq*t), np.ones(size)))
                coef = np.linalg.lstsq(basis, x[:, c], rcond=None)[0]
                residual = x[:, c] - basis @ coef
                return float(np.mean(residual**2)), coef
            # Bound refinement to neighboring residual-ranked coarse bins.
            # A 24-step golden search removes the 0.1 Hz grid residual floor.
            lo, hi = float(bank[max(0, best-1)]), float(bank[min(len(bank)-1, best+1)])
            f1, f2 = hi-golden*(hi-lo), lo+golden*(hi-lo)
            y1, y2 = fit(f1), fit(f2)
            for _ in range(24):
                if y1[0] <= y2[0]:
                    hi, f2, y2 = f2, f1, y1
                    f1 = hi-golden*(hi-lo)
                    y1 = fit(f1)
                else:
                    lo, f1, y1 = f1, f2, y2
                    f2 = lo+golden*(hi-lo)
                    y2 = fit(f2)
            freq, (power, coef) = (f1, y1) if y1[0] <= y2[0] else (f2, y2)
            signal = math.hypot(coef[0], coef[1]) / math.sqrt(2)
            noise = math.sqrt(max(0., power))
            boundary = min(abs(freq-bank[0]), abs(freq-bank[-1])) < 2e-5
            channels.append({"frequency_hz": float(freq), "tone_rms": signal, "residual_rms": noise,
                             "residual_to_tone_db": 20*math.log10(max(noise, 1e-15)/max(signal, 1e-15)),
                             "search_boundary": bool(boundary),
                             "frequency_estimation_status": "SEARCH_BOUNDARY" if boundary else "REFINED_LOCAL_FIT",
                             "frequency_bracket_hz": float(hi-lo)})
        rows.append({"start_frame": start, "channels": channels})
    def values(key, channel):
        return [r["channels"][channel][key] for r in rows if r["channels"][channel][key] is not None]
    return {"requested_frequency_hz": frequency, "window_frames": size, "startup_excluded_frames": 0,
            "frequency_search_half_width_hz": 3., "refinement_iterations": 24,
            "coarse_selection": "LEAST_SQUARES_EXPLAINED_ENERGY",
            "frequency_hz": [distribution(values("frequency_hz", c)) for c in range(2)],
            "residual_to_tone_db": [distribution(values("residual_to_tone_db", c)) for c in range(2)],
            "silent_windows_per_channel": [sum(r["channels"][c]["frequency_estimation_status"] == "SILENT_WINDOW" for r in rows) for c in range(2)],
            "windows": rows, "interpretation": "Refined local sine-fit residual includes quantization, modulation and model/search error. Search-boundary fits are limited by the declared band. Not calibrated THD+N or continuity."}


def align_window(reference, captured, capture_start, frames, max_lag):
    lo, hi = max(0, capture_start-max_lag), min(len(reference), capture_start+frames+max_lag)
    if hi-lo < frames:
        return {"capture_start_frame": capture_start, "status": "INSUFFICIENT_REFERENCE"}
    y = np.array(captured[capture_start:capture_start+frames], dtype=float, copy=True)
    y -= y.mean(axis=0)
    x = np.array(reference[lo:hi], dtype=float, copy=True)
    nfft = 1 << (len(x)+frames-2).bit_length()
    cross, energy = np.zeros(len(x)-frames+1), np.zeros(len(x)-frames+1)
    for c in range(2):
        cross += np.fft.irfft(np.fft.rfft(x[:, c], nfft)*np.fft.rfft(y[::-1, c], nfft), nfft)[frames-1:len(x)]
        sums = np.concatenate(([0.], np.cumsum(x[:, c])))
        squares = np.concatenate(([0.], np.cumsum(x[:, c]**2)))
        energy += np.maximum(0, squares[frames:]-squares[:-frames]-(sums[frames:]-sums[:-frames])**2/frames)
    denominator = np.sqrt(energy*np.sum(y*y))
    corr = np.divide(cross, denominator, out=np.zeros_like(cross), where=denominator > 0)
    best = int(np.argmax(corr))
    outside = corr.copy()
    outside[max(0, best-8):best+9] = -1
    peak, second = float(corr[best]), float(np.max(outside))
    margin = peak-second
    status = "MATCH" if peak >= .65 and margin >= .03 else "AMBIGUOUS_OR_LOW_CONFIDENCE"
    ref_start = lo+best
    ref = x[best:best+frames]
    ref -= ref.mean(axis=0)
    norm = float(np.sum(ref*ref))
    gain = float(np.sum(ref*y))/norm if norm else 0.
    return {"capture_start_frame": capture_start, "reference_start_frame": ref_start,
            "lag_frames": capture_start-ref_start, "lag_ms": (capture_start-ref_start)/48,
            "correlation": peak, "second_peak_correlation": second, "ambiguity_margin": margin,
            "gain": gain, "aligned_residual_lsb": float(np.sqrt(np.mean((y-gain*ref)**2))), "status": status}


def alignment(reference, captured, maximum_lag_ms=500):
    if not math.isfinite(maximum_lag_ms) or not 1 <= maximum_lag_ms <= 2000:
        raise ValueError("Alignment lag must be 1..2000 ms")
    frames = 4096
    last = min(len(captured), len(reference))-frames
    starts = np.unique(np.linspace(0, max(0, last), min(64, max(1, last//FS+1))).astype(int))
    rows = [align_window(reference, captured, int(s), frames, round(maximum_lag_ms*48))
            for s in starts if s+frames <= len(captured)]
    good = [r for r in rows if r["status"] == "MATCH"]
    slope = residual = None
    if len(good) >= 3:
        x = np.array([r["capture_start_frame"] for r in good], dtype=float)
        y = np.array([r["lag_frames"] for r in good], dtype=float)
        m, b = np.polyfit(x, y, 1)
        slope, residual = float(m*1e6), distribution(y-(m*x+b))
    return {"scope": "FILE_COORDINATE_ALIGNMENT_NOT_HARDWARE_LATENCY", "window_frames": frames,
            "maximum_search_lag_ms": maximum_lag_ms, "accepted_windows": len(good), "windows": rows,
            "lag_ms": distribution([r["lag_ms"] for r in good]), "relative_file_rate_ppm": slope,
            "detrended_lag_residual_frames": residual,
            "interpretation": "File origins need a measured common clock/trigger before lag is hardware latency. Periodic/silent matches are rejected. ASRC residual is not packet loss."}


def latency_observations(path):
    """Summarize independently acquired timestamps; no inferred synchronization."""
    v = read_json(path)
    if v.get("schema") != "widac-latency-observations-v1":
        raise ValueError("Expected latency observations schema")
    rows = v.get("observations")
    if not isinstance(rows, list) or not 1 <= len(rows) <= 100000:
        raise ValueError("Latency requires 1..100000 observations")
    basis = v.get("clock_basis")
    calibrated = basis in ("common-hardware-trigger", "common-host-monotonic", "measured-clock-calibration")
    offset = v.get("capture_minus_source_clock_offset_us", 0)
    uncertainty = v.get("clock_uncertainty_us")
    if not isinstance(offset, (int, float)) or not math.isfinite(offset):
        raise ValueError("Finite clock offset required")
    if uncertainty is not None and (not isinstance(uncertainty, (int, float)) or not math.isfinite(uncertainty) or uncertainty < 0):
        raise ValueError("Clock uncertainty must be finite and nonnegative")
    seen, values = set(), []
    for row in rows:
        key = row.get("measurement_id")
        if not isinstance(key, str) or not key or key in seen:
            raise ValueError("Unique measurement IDs required")
        seen.add(key)
        a, b = row.get("source_event_us"), row.get("capture_event_us")
        if not all(isinstance(x, (int, float)) and math.isfinite(x) and x >= 0 for x in (a, b)):
            raise ValueError("Invalid event timestamp")
        values.append((b-a-offset)/1000)
    provenance = v.get("calibration_evidence")
    established = calibrated and uncertainty is not None and isinstance(provenance, str) and bool(provenance)
    inconsistent = established and min(values) < -uncertainty/1000
    status = "INCONSISTENT_CLOCK_BINDING" if inconsistent else "DECLARED_CALIBRATED_OBSERVATIONS" if established else "UNCALIBRATED_OBSERVATIONS"
    return {"file": Path(path).name, "sha256": file_hash(path), "status": status,
            "clock_basis": basis, "clock_uncertainty_us": uncertainty,
            "calibration_evidence": provenance, "observed_difference_ms": distribution(values),
            "hardware_latency_ms": distribution(values) if established and not inconsistent else None,
            "interpretation": "Timestamp identity, trigger path and calibration evidence are supplied by the physical campaign, not verified by this offline summarizer. Unsynchronized clocks never produce a hardware-latency result."}


def trial_summary(path):
    v = read_json(path)
    if v.get("schema") != "widac-physical-trial-v1":
        raise ValueError("Expected original WiDAC trial receipt")
    start = v.get("audioStartupDiagnosticsWindow") or {}
    source = (v.get("sourceHidCaptureWindow") or {}).get("counterDeltas") or {}
    sink = (v.get("sinkHidCaptureWindow") or {}).get("counterDeltas") or {}
    host_keys = ("hostDevicePositionGapFrames", "hostDevicePositionOverlapFrames", "hostSilentPacketCount",
                 "hostDiscontinuityPacketCount", "hostTimestampErrorPacketCount", "hostBufferErrorCount",
                 "hostEventTimeoutCount", "hostServiceDeadlineMissCount")
    return {"file": Path(path).name, "sha256": file_hash(path), "original_outcome": v.get("outcome"),
            "original_capture_strict_outcome": v.get("captureStrictOutcome"),
            "original_capture_strict_reasons": v.get("captureStrictOutcomeReasons"),
            "host_continuity_clean": v.get("hostContinuityClean"), "host_failures": v.get("hostContinuityFailures"),
            "host_counters": {k: v.get(k) for k in host_keys},
            "source_counters_in_bounded_window": source, "sink_counters_in_bounded_window": sink,
            "startup": {k: start.get(k) for k in ("outcome", "reasons", "targetFrames", "prefillWaitFrames",
                        "hardUnderflowFrames", "hardUnderflowEvents", "sessionResetSilenceFrames",
                        "streamStartTelemetry", "profileValidated", "maximumSampleGapMilliseconds")},
            "signal": v.get("signal"), "original_tone_outcome": (v.get("toneAnalysis") or {}).get("outcome"),
            "tone_analysis_skipped_frames": (v.get("toneAnalysis") or {}).get("skippedFrames"),
            "interpretation": "Original verdicts and counters preserved. ASRC sequence mismatch is not reclassified as packet loss. Recorded counter-window uncertainty still applies."}


def recording(path, reference=None, trial=None, tone_hz=None, maximum_lag_ms=500):
    samples = pcm_wave(path)
    result = {"schema": "widac-recording-evaluation-v1", "evidence_class": "OFFLINE_RECORDING_ANALYSIS",
              "physical_acceptance": "HOLD", "input": Path(path).name, "input_sha256": file_hash(path),
              "input_bytes": Path(path).stat().st_size, "waveform": waveform_metrics(samples)}
    if trial:
        result["trial"] = trial_summary(trial)
    if tone_hz is not None:
        result["tone"] = tone_metrics(samples, tone_hz)
    if reference:
        result["reference"] = {"file": Path(reference).name, "sha256": file_hash(reference)}
        result["alignment"] = alignment(pcm_wave(reference), samples, maximum_lag_ms)
    return result


def evaluate_series(path):
    v = read_json(path)
    if v.get("schema") != "widac-persistent-source-capture-lifecycle-v1":
        raise ValueError("Expected original persistent-source lifecycle summary")
    rows = v.get("trials", [])
    full = len(rows) == v.get("cyclesCompleted") == v.get("cyclesRequested") == 20
    silent = sum(r.get("initial10msMaximumAbsoluteSample") == 0 for r in rows)
    unknown = sum(r.get("initial10msMaximumAbsoluteSample") is None for r in rows)
    keys = ("hostPositionGaps", "hostPositionOverlaps", "sinkRxMissingPackets", "sinkRxDrops",
            "sourceTxErrors", "sinkHardUnderflowFrames", "sinkSteadyUsbUnderflowFrames")
    faults = [{"cycle": r.get("cycle"), "counter": k, "value": r[k]} for r in rows for k in keys if r.get(k) not in (0, None)]
    missing = [{"cycle": r.get("cycle"), "counter": k} for r in rows for k in keys if r.get(k) is None]
    failure = any(r.get("outcome") != "PASS" for r in rows) or silent > 2 or bool(faults)
    outcome = "FAIL" if failure else "INCONCLUSIVE" if not full or unknown or missing else "PASS-SUMMARY-ONLY"
    return {"schema": "widac-lifecycle-comparison-v1", "physical_acceptance": "HOLD",
            "file": Path(path).name, "sha256": file_hash(path), "original_outcome": v.get("outcome"),
            "cycles": len(rows), "original_passes": sum(r.get("outcome") == "PASS" for r in rows),
            "silent_first_10ms_slices": silent, "unknown_first_slices": unknown, "new_faults": faults,
            "missing_summary_counters": missing, "r27_summary_gate": outcome,
            "criteria": "20/20 cycles; all original startup verdicts PASS; at most 2 silent first 10ms slices; no new faults. Raw traces, USB FIFO, identities and physical acceptance independently required.",
            "first_read_available_frames": distribution([r["sinkFirstReadAvailableFrames"] for r in rows if r.get("sinkFirstReadAvailableFrames") is not None])}


def compare(manifest):
    config, root = read_json(manifest), Path(manifest).parent
    rows = config.get("candidates")
    if config.get("schema") != "widac-recording-comparison-input-v1" or not isinstance(rows, list) or not 1 <= len(rows) <= 64:
        raise ValueError("Expected comparison manifest with 1..64 candidates")
    candidates, labels = [], set()
    for row in rows:
        label = row.get("label")
        if not isinstance(label, str) or not label or label in labels:
            raise ValueError("Candidate labels must be unique nonempty strings")
        labels.add(label)
        resolve = lambda key: root/row[key] if row.get(key) else None
        result = {"label": label, "declared_identity": row.get("identity", {}),
                  "identity_verification": "DECLARED_NOT_DEVICE_VERIFIED"}
        if resolve("wav"):
            result["recording"] = recording(resolve("wav"), resolve("reference"), resolve("trial"), row.get("tone_hz"), row.get("maximum_lag_ms", 500))
        elif resolve("trial"):
            result["trial"] = trial_summary(resolve("trial"))
        if resolve("series"):
            result["series"] = evaluate_series(resolve("series"))
        if resolve("latency"):
            result["latency"] = latency_observations(resolve("latency"))
        if not any(k in result for k in ("recording", "trial", "series", "latency")):
            raise ValueError("Candidate has no usable evidence")
        candidates.append(result)
    return {"schema": "widac-recording-comparison-v1", "physical_acceptance": "HOLD",
            "manifest": Path(manifest).name, "manifest_sha256": file_hash(manifest), "candidates": candidates,
            "automatic_ranking": False,
            "interpretation": "Match source, firmware hashes, prefill, network and host settings. Unmatched populations are not A/B evidence. Original receipts never revised."}


def write_html(report, path):
    cards = []
    for c in report.get("candidates", [{"label": report.get("input", "WiDAC evaluation"), "recording": report}]):
        rec = c.get("recording", {})
        w, trial, series = rec.get("waveform", {}), rec.get("trial", c.get("trial", {})), c.get("series", rec if "r27_summary_gate" in rec else {})
        a = rec.get("alignment", {})
        values = {"Original trial": trial.get("original_outcome"), "Original strict capture": trial.get("original_capture_strict_outcome"),
                  "Host continuity clean": trial.get("host_continuity_clean"), "Recording seconds": w.get("seconds"),
                  "Leading zero frames": w.get("leading_exact_zero_frames"), "All zero frames (waveform only)": w.get("exact_zero_frames"),
                  "R27 summary gate": series.get("r27_summary_gate"), "Silent first slices": series.get("silent_first_10ms_slices"),
                  "Accepted alignment windows": a.get("accepted_windows"), "File-relative rate ppm": a.get("relative_file_rate_ppm")}
        table = "".join("<tr><th>"+html.escape(k)+"</th><td>"+html.escape(str(v) if v is not None else "not supplied")+"</td></tr>" for k, v in values.items())
        cards.append("<section><h2>"+html.escape(c["label"])+"</h2><table>"+table+"</table></section>")
    payload = html.escape(json.dumps(report, indent=2, allow_nan=False))
    page = """<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>WiDAC recording comparison</title><style>body{font:16px system-ui,sans-serif;background:#101a26;color:#e7eef7;max-width:1100px;margin:auto;padding:32px}h2{font-size:1.25rem}p{line-height:1.6}.tag{background:#563e08;color:#ffe4a0;padding:6px 12px;border-radius:6px}main{display:grid;grid-template-columns:repeat(auto-fit,minmax(320px,1fr));gap:20px}section{background:#182738;padding:20px;border-radius:10px}table{width:100%;border-collapse:collapse}th,td{font-size:14px;padding:8px;text-align:left;border-bottom:1px solid #35465b}th{font-weight:500}pre{white-space:pre-wrap;overflow-wrap:anywhere;font-size:12px;background:#172330;padding:20px}summary{cursor:pointer;margin:24px 0}</style>
<h1>WiDAC recording comparison</h1><span class="tag">Experimental · Draft / HOLD</span>
<p>Full-window observations, original trial verdicts and source-loss counters remain separate. Waveform silence can be legitimate audio. Correlation measures file alignment; hardware latency requires a calibrated common time reference. This report does not grant physical acceptance.</p><main>"""
    Path(path).write_text(page+"".join(cards)+"</main><details><summary>Complete machine-readable evidence</summary><pre>"+payload+"</pre></details></html>", encoding="utf-8")


def adverse(v):
    if isinstance(v, dict):
        return any(v.get(k) == "FAIL" for k in ("original_outcome", "r27_summary_gate")) or any(adverse(x) for x in v.values())
    return isinstance(v, list) and any(adverse(x) for x in v)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    mode = ap.add_mutually_exclusive_group(required=True)
    for name in ("wav", "trial", "series", "compare"):
        mode.add_argument("--"+name, type=Path)
    ap.add_argument("--trial-receipt", type=Path)
    ap.add_argument("--reference", type=Path)
    ap.add_argument("--tone-hz", type=float)
    ap.add_argument("--maximum-lag-ms", type=float, default=500)
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument("--html", type=Path)
    args = ap.parse_args()
    if args.output.exists() or args.html and args.html.exists():
        ap.error("Output exists; choose fresh paths to preserve evidence")
    if not args.wav and any(x is not None for x in (args.trial_receipt, args.reference, args.tone_hz)):
        ap.error("Recording options require --wav")
    try:
        if args.wav:
            report = recording(args.wav, args.reference, args.trial_receipt, args.tone_hz, args.maximum_lag_ms)
        elif args.trial:
            report = {"schema": "widac-recording-evaluation-v1", "physical_acceptance": "HOLD", "trial": trial_summary(args.trial)}
        elif args.series:
            report = evaluate_series(args.series)
        else:
            report = compare(args.compare)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(report, indent=2, allow_nan=False)+"\n", encoding="utf-8")
        if args.html:
            args.html.parent.mkdir(parents=True, exist_ok=True)
            write_html(report, args.html)
        print(json.dumps({"schema": report["schema"], "output": str(args.output), "physical_acceptance": "HOLD"}))
        return 4 if adverse(report) else 0
    except (OSError, ValueError, TypeError, KeyError) as e:
        print(json.dumps({"error": str(e), "physical_acceptance": "HOLD"}), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())

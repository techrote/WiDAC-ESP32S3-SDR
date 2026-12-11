import importlib.util
import json
import struct
import tempfile
import unittest
import wave
from pathlib import Path
import numpy as np

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("evaluate_recordings", HERE / "evaluate_recordings.py")
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)


def write_wav(path, samples):
    with wave.open(str(path), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(48000)
        w.writeframes(np.asarray(samples, dtype="<i2").tobytes())


class RecordingEvaluation(unittest.TestCase):
    def test_full_window_and_stereo(self):
        x = np.full((96000, 2), [1000, -1000], dtype=np.int16)
        x[:960] = 0
        x[9000:9347] = 0
        result = m.waveform_metrics(x)
        self.assertEqual(result["leading_exact_zero_frames"], 960)
        self.assertEqual(result["exact_zero_frames"], 1307)
        self.assertEqual(result["zero_run_count"], 2)
        self.assertTrue(result["first_10ms_exactly_silent"])
        self.assertAlmostEqual(result["stereo_correlation"], -1)
        self.assertEqual(result["near_full_scale_samples"], [0, 0])

    def test_zero_run_across_stream_chunk(self):
        x = np.ones((480000 + 1000, 2), dtype=np.int16)
        x[479000:480500] = 0
        result = m.waveform_metrics(x)
        self.assertEqual(result["zero_run_count"], 1)
        self.assertEqual(result["longest_zero_run_frames"], 1500)
        self.assertEqual(result["largest_zero_runs_at_least_1ms"], [{"start_frame": 479000, "frames": 1500}])

    def test_all_silence_and_empty_first_window(self):
        result = m.waveform_metrics(np.zeros((480001, 2), dtype=np.int16))
        self.assertIsNone(result["first_nonzero_ms"])
        self.assertEqual(result["zero_run_count"], 1)
        self.assertEqual(result["longest_zero_run_frames"], 480001)
        result = m.waveform_metrics(np.zeros((10, 2), dtype=np.int16))
        self.assertFalse(result["first_10ms_complete"])

    def test_extreme_pcm_difference_no_int16_wrap(self):
        x = np.tile([[-32768, 32767], [32767, -32768]], (1000, 1)).astype(np.int16)
        result = m.waveform_metrics(x)
        self.assertEqual(result["adjacent_sample_step_lsb_percentiles"]["100"], 65535)
        self.assertEqual(result["near_full_scale_samples"], [2000, 2000])

    def test_valid_wave_and_truncated_rejected(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.wav"
            x = np.arange(1000, dtype=np.int16).reshape(-1, 2)
            write_wav(p, x)
            mapped = m.pcm_wave(p)
            np.testing.assert_array_equal(mapped, x)
            del mapped
            data = p.read_bytes()
            p.write_bytes(data[:-1])
            with self.assertRaises(ValueError):
                m.pcm_wave(p)

    def test_format_rejected(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.wav"
            write_wav(p, np.ones((500, 2), dtype=np.int16))
            data = bytearray(p.read_bytes())
            struct.pack_into("<I", data, 24, 44100)
            p.write_bytes(data)
            with self.assertRaises(ValueError):
                m.pcm_wave(p)

    def test_nonperiodic_lag(self):
        rng = np.random.default_rng(17)
        reference = rng.integers(-12000, 12001, (48000*4, 2), dtype=np.int16)
        capture = np.concatenate((np.zeros((720, 2), dtype=np.int16), reference))[:len(reference)]
        result = m.alignment(reference, capture, 50)
        self.assertGreaterEqual(result["accepted_windows"], 3)
        self.assertAlmostEqual(result["lag_ms"]["median"], 15, places=3)
        self.assertAlmostEqual(result["relative_file_rate_ppm"], 0, places=6)

    def test_tone_does_not_invent_absolute_latency(self):
        t = np.arange(96000) / 48000
        x = np.round(10000*np.sin(2*np.pi*997*t)).astype(np.int16)
        x = np.column_stack((x, -x))
        result = m.alignment(x, x, 100)
        self.assertEqual(result["accepted_windows"], 0)
        self.assertIsNone(result["lag_ms"]["median"])

    def test_low_confidence(self):
        rng = np.random.default_rng(19)
        x = rng.integers(-10000, 10001, (96000, 2), dtype=np.int16)
        y = rng.integers(-10000, 10001, (96000, 2), dtype=np.int16)
        self.assertEqual(m.alignment(x, y, 50)["accepted_windows"], 0)

    def test_local_sine_fit_and_channel_inversion(self):
        t = np.arange(12000)/48000
        x = np.round(10000*np.sin(2*np.pi*997*t)).astype(np.int16)
        result = m.tone_metrics(np.column_stack((x, -x)), 997)
        self.assertAlmostEqual(result["frequency_hz"][0]["median"], 997, delta=2e-5)
        self.assertLess(result["residual_to_tone_db"][0]["median"], -80)
        self.assertAlmostEqual(result["residual_to_tone_db"][0]["median"], result["residual_to_tone_db"][1]["median"], places=6)

    def test_refined_off_grid_sine_and_silent_window(self):
        t = np.arange(12000)/48000
        x = np.round(10000*np.sin(2*np.pi*997.043*t + .2)).astype(np.int16)
        y = np.round(9000*np.sin(2*np.pi*997.081*t - .3)).astype(np.int16)
        result = m.tone_metrics(np.column_stack((x, y)), 997)
        for c, truth in enumerate((997.043, 997.081)):
            self.assertAlmostEqual(result["frequency_hz"][c]["median"], truth, delta=2e-5)
            self.assertLess(result["residual_to_tone_db"][c]["median"], -80)
            self.assertFalse(result["windows"][0]["channels"][c]["search_boundary"])
        result = m.tone_metrics(np.zeros((12000, 2), dtype=np.int16), 997)
        self.assertEqual(result["silent_windows_per_channel"], [1, 1])
        self.assertIsNone(result["frequency_hz"][0]["median"])
        self.assertIsNone(result["residual_to_tone_db"][0]["median"])

    def test_low_frequency_coarse_ranking_uses_residual(self):
        # Raw complex magnitude selects 19.9 Hz for the left channel and
        # brackets [19.8, 20.0], excluding this valid off-grid 20.043 Hz tone.
        t = np.arange(12000)/48000
        truths = (20.043, 20.081)
        phases = (.2, -.3)
        channels = [np.round(10000*np.sin(2*np.pi*f*t + phase)).astype(np.int16)
                    for f, phase in zip(truths, phases)]
        result = m.tone_metrics(np.column_stack(channels), 20)
        self.assertEqual(result["coarse_selection"], "LEAST_SQUARES_EXPLAINED_ENERGY")
        for c, truth in enumerate(truths):
            self.assertAlmostEqual(result["frequency_hz"][c]["median"], truth, delta=2e-5)
            self.assertLess(result["residual_to_tone_db"][c]["median"], -80)
            self.assertFalse(result["windows"][0]["channels"][c]["search_boundary"])

    def test_tone_outside_search_band_retains_boundary_status(self):
        t = np.arange(12000)/48000
        x = np.round(10000*np.sin(2*np.pi*1001*t + .2)).astype(np.int16)
        result = m.tone_metrics(np.column_stack((x, -x)), 997)
        for c in range(2):
            row = result["windows"][0]["channels"][c]
            self.assertTrue(row["search_boundary"])
            self.assertEqual(row["frequency_estimation_status"], "SEARCH_BOUNDARY")
            self.assertLessEqual(row["frequency_hz"], 1000.)
            self.assertGreater(row["frequency_hz"], 999.99998)

    def test_r27_historical_negative_preserved(self):
        root = HERE.parents[3]
        path = root / "evidence/widac-audio-udp/physical/r26-capture-lifecycle-20x10s-20261201/series-summary.json"
        result = m.evaluate_series(path)
        self.assertEqual(result["original_outcome"], "FAIL")
        self.assertEqual(result["original_passes"], 15)
        self.assertEqual(result["silent_first_10ms_slices"], 19)
        self.assertEqual(result["r27_summary_gate"], "FAIL")
        self.assertTrue(m.adverse(result))

    def test_r26_short_read_negative_preserved(self):
        root = HERE.parents[3]
        path = root / "evidence/widac-audio-udp/physical/r26-matched-ch13-sequence-300s-repeat-20261201/trial-receipt.json"
        result = m.trial_summary(path)
        self.assertEqual(result["startup"]["hardUnderflowFrames"], 347)
        self.assertEqual(result["sink_counters_in_bounded_window"]["rxMissingPackets"], 0)
        self.assertEqual(result["original_outcome"], "FAIL")
        self.assertTrue(result["host_continuity_clean"])

    def test_missing_series_counters_not_pass(self):
        row = {"outcome": "PASS", "initial10msMaximumAbsoluteSample": 100}
        v = {"schema": "widac-persistent-source-capture-lifecycle-v1",
             "cyclesCompleted": 20, "cyclesRequested": 20, "trials": [dict(row, cycle=i+1) for i in range(20)]}
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "series.json"
            path.write_text(json.dumps(v))
            self.assertEqual(m.evaluate_series(path)["r27_summary_gate"], "INCONCLUSIVE")

    def test_html_escapes_untrusted_labels(self):
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "report.html"
            m.write_html({"candidates": [{"label": "<script>bad()</script>"}]}, path)
            text = path.read_text()
            self.assertNotIn("<script>bad()", text)
            self.assertIn("&lt;script&gt;", text)

    def test_invalid_input_cannot_claim_success(self):
        with self.assertRaises(ValueError):
            m.distribution([float("nan")])
        with self.assertRaises(ValueError):
            m.alignment(np.ones((5000, 2)), np.ones((5000, 2)), -1)


    def test_calibrated_and_uncalibrated_latency(self):
        v = {"schema": "widac-latency-observations-v1", "clock_basis": "common-host-monotonic",
             "clock_uncertainty_us": 100, "calibration_evidence": "owner-trigger-001.json",
             "observations": [{"measurement_id": str(i), "source_event_us": i*100000, "capture_event_us": i*100000+20000+i*1000} for i in range(4)]}
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "latency.json"
            path.write_text(json.dumps(v))
            result = m.latency_observations(path)
            self.assertEqual(result["hardware_latency_ms"]["median"], 21.5)
            v["clock_basis"] = "independent-unsynchronized"
            path.write_text(json.dumps(v))
            result = m.latency_observations(path)
            self.assertIsNone(result["hardware_latency_ms"])
            self.assertEqual(result["status"], "UNCALIBRATED_OBSERVATIONS")

    def test_bad_latency_clock_binding(self):
        v = {"schema": "widac-latency-observations-v1", "clock_basis": "common-host-monotonic",
             "clock_uncertainty_us": 1, "calibration_evidence": "trigger",
             "observations": [{"measurement_id": "0", "source_event_us": 1000, "capture_event_us": 0}]}
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "latency.json"
            path.write_text(json.dumps(v))
            result = m.latency_observations(path)
            self.assertEqual(result["status"], "INCONSISTENT_CLOCK_BINDING")
            self.assertIsNone(result["hardware_latency_ms"])


if __name__ == "__main__":
    unittest.main()

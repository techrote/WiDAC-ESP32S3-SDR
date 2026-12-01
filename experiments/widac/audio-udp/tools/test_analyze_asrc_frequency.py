from __future__ import annotations

import datetime as dt
import importlib.util
import tempfile
import unittest
import wave
from pathlib import Path

import numpy as np


SCRIPT = Path(__file__).with_name("analyze_asrc_frequency.py")
SPEC = importlib.util.spec_from_file_location("analyze_asrc_frequency", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
ANALYZER = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(ANALYZER)


class AsrcFrequencyAnalysisTests(unittest.TestCase):
    def test_combines_source_and_sink_rate_corrections_multiplicatively(self) -> None:
        combined = ANALYZER.combined_ppm(300.0, 1700.0)
        expected = ((1.0003 * 1.0017) - 1.0) * 1_000_000.0
        self.assertAlmostEqual(combined, expected, places=9)
        self.assertAlmostEqual(combined, 2000.51, places=6)

    def test_estimates_known_pcm_tone_from_both_stereo_channels(self) -> None:
        sample_rate = 48_000
        expected_hz = 997.0
        ppm = ANALYZER.combined_ppm(-200.0, 1750.0)
        actual_hz = expected_hz * (1.0 + ppm / 1_000_000.0)
        samples = np.arange(sample_rate, dtype=np.float64)
        signal = np.rint(6000 * np.sin(2 * np.pi * actual_hz * samples / sample_rate)).astype("<i2")
        stereo = np.column_stack((signal, signal)).astype("<i2")
        start = dt.datetime(2026, 1, 1, tzinfo=dt.timezone.utc)

        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "tone.wav"
            with wave.open(str(path), "wb") as recording:
                recording.setnchannels(2)
                recording.setsampwidth(2)
                recording.setframerate(sample_rate)
                recording.writeframes(stereo.tobytes())
            windows = ANALYZER.load_tone_windows(path, start, expected_hz, 0.25, 0.1)

        self.assertEqual(len(windows), 3)
        for window in windows:
            self.assertAlmostEqual(window["frequencyHz"], actual_hz, delta=0.03)

    def test_nearest_hid_pairing_respects_the_declared_window(self) -> None:
        timestamp = dt.datetime(2026, 1, 1, tzinfo=dt.timezone.utc)
        window = {"timeUtc": timestamp + dt.timedelta(seconds=1.0)}
        samples = [
            (timestamp + dt.timedelta(seconds=0.95), 100.0, 950),
            (timestamp + dt.timedelta(seconds=1.05), 200.0, 1050),
        ]
        paired = ANALYZER.nearest_hid(window, samples, 0.0, 0.06)
        self.assertEqual(paired, samples[0])
        self.assertIsNone(ANALYZER.nearest_hid(window, samples, 0.5, 0.06))


if __name__ == "__main__":
    unittest.main()

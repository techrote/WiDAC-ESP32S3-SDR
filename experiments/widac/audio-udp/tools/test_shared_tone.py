from __future__ import annotations

import struct
import tempfile
import unittest
import uuid
from pathlib import Path

import numpy as np

from analyze_shared_tone import analyze


RATE = 48_000


def write_tone(path: Path, *, frequency: float = 997.0, amplitude: float = 0.1,
               encoding: str = "float", silence: bool = False, extensible: bool = False,
               second_channel_scale: float = 1.0) -> None:
    frames = RATE * 3
    positions = np.arange(frames, dtype=np.float64) / RATE
    mono = np.zeros(frames) if silence else amplitude * np.sin(2 * np.pi * frequency * positions)
    stereo = np.column_stack((mono, mono * second_channel_scale))
    if encoding == "float":
        data = stereo.astype("<f4").tobytes()
        if extensible:
            subformat = uuid.UUID("00000003-0000-0010-8000-00aa00389b71").bytes_le
            fmt = struct.pack("<HHIIHHHHI", 0xFFFE, 2, RATE, RATE * 8, 8, 32, 22, 32, 3) + subformat
        else:
            fmt = struct.pack("<HHIIHHH", 3, 2, RATE, RATE * 8, 8, 32, 0)
    elif encoding == "pcm16":
        quantized = np.clip(np.rint(stereo * 32767), -32768, 32767).astype("<i2")
        data = quantized.tobytes()
        fmt = struct.pack("<HHIIHH", 1, 2, RATE, RATE * 4, 4, 16)
    else:
        raise ValueError(encoding)
    chunks = b"fmt " + struct.pack("<I", len(fmt)) + fmt
    chunks += b"data" + struct.pack("<I", len(data)) + data
    riff = b"WAVE" + chunks
    path.write_bytes(b"RIFF" + struct.pack("<I", len(riff)) + riff)


class SharedToneAnalyzerTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory(prefix="widac-shared-tone-")
        self.root = Path(self.temp.name)

    def tearDown(self) -> None:
        self.temp.cleanup()

    def test_float_tone_passes(self) -> None:
        path = self.root / "float.wav"
        write_tone(path)
        self.assertEqual(analyze(path, 997.0, 0.1)["outcome"], "PASS")

    def test_pcm16_tone_passes(self) -> None:
        path = self.root / "pcm16.wav"
        write_tone(path, encoding="pcm16")
        self.assertEqual(analyze(path, 997.0, 0.1)["outcome"], "PASS")

    def test_extensible_float_tone_passes(self) -> None:
        path = self.root / "extensible-float.wav"
        write_tone(path, extensible=True)
        self.assertEqual(analyze(path, 997.0, 0.1)["outcome"], "PASS")

    def test_silence_fails(self) -> None:
        path = self.root / "silence.wav"
        write_tone(path, silence=True)
        self.assertEqual(analyze(path, 997.0, 0.1)["outcome"], "FAIL")

    def test_wrong_frequency_fails(self) -> None:
        path = self.root / "wrong-frequency.wav"
        write_tone(path, frequency=1100.0)
        self.assertEqual(analyze(path, 997.0, 0.1)["outcome"], "FAIL")

    def test_one_silent_channel_fails(self) -> None:
        path = self.root / "one-silent-channel.wav"
        write_tone(path, second_channel_scale=0.0)
        result = analyze(path, 997.0, 0.1)
        self.assertEqual(result["outcome"], "FAIL")
        self.assertEqual(result["channelsAnalysis"][0]["outcome"], "PASS")
        self.assertEqual(result["channelsAnalysis"][1]["outcome"], "FAIL")

    def test_antiphase_channels_fail_even_when_mono_average_is_silent(self) -> None:
        path = self.root / "antiphase.wav"
        write_tone(path, second_channel_scale=-1.0)
        result = analyze(path, 997.0, 0.1)
        self.assertEqual(result["outcome"], "FAIL")
        self.assertTrue(all(channel["outcome"] == "PASS" for channel in result["channelsAnalysis"]))
        self.assertLess(result["leftRightCorrelation"], -0.99)


if __name__ == "__main__":
    unittest.main()

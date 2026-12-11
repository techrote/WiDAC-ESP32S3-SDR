# WiDAC recording evaluator

The evaluator reads existing WAV recordings and JSON receipts. It does not open
audio, HID or serial devices, start a stream, or modify firmware. Ordinary USB
audio operation does not need this application.

## Portable Windows application

Extract the complete **widac-r002-windows-evaluator** artifact. Keep
`WiDAC-Evaluate.exe` beside its `_internal` directory. Double-click the executable
to open the file picker. Select **Recording**, **Trial receipt**, **Lifecycle
series**, or **Comparison manifest**, choose the existing input and an output
folder, then select **Analyse files**. Each run creates a new folder containing
`report.json` and `report.html`; the HTML report opens in the default browser.
No installation or proprietary audio driver is required for offline analysis.

The command-line interface is also available in PowerShell:

~~~powershell
.\WiDAC-Evaluate.exe --wav .\sink-capture.wav --trial-receipt .\trial-receipt.json --output .\analysis-01.json --html .\analysis-01.html
.\WiDAC-Evaluate.exe --series .\series-summary.json --output .\lifecycle-01.json --html .\lifecycle-01.html
.\WiDAC-Evaluate.exe --compare .\comparison.json --output .\comparison-01.json --html .\comparison-01.html
~~~

For a known pure tone, add `--tone-hz 997`. This fits complete 250 ms windows,
starting at the beginning of the recording. Any final partial window is omitted
from the tone fit; full-window waveform metrics still retain every frame. The
search is bounded to the declared tone plus or minus 3 Hz, then refined locally.
Boundary fits and silent windows are identified in JSON. Drift outside this band,
particularly at high frequencies, is outside this measurement. Residual energy
is not calibrated THD+N. Do not use tone correlation as a loss or absolute-latency oracle.

Exit codes are **0** for completed analysis without an inherited FAIL,
**4** when original adverse verdicts remain, and **2** for invalid input or an
analysis error. Code 0 does not grant physical acceptance.

## Python on Windows or Linux

Use Python 3.12 and the pinned numerical dependency:

~~~text
python -m pip install -r experiments/widac/audio-udp/tools/requirements-audio-analysis.txt
python experiments/widac/audio-udp/tools/evaluate_recordings.py --help
python experiments/widac/audio-udp/tools/evaluate_gui.py
~~~

The portable application is built on Windows with pinned PyInstaller 6.22.3.
Its build artifact includes the installed dependency versions, source identity,
and hashes of every delivered file. The workflow executes the packaged
application against generated PCM, a historical failing lifecycle receipt and
the desktop widget initialization path. These are hosted Windows checks.

## What the report means

- **Full-window waveform observations** retain startup, exact-zero runs, channel
  levels, clipping, sample steps and stereo relationships. Intended silence and
  concealed zeros cannot be distinguished from WAV samples alone.
- **Original trial verdicts and counters** retain network, ring, USB and host
  distinctions. Clean host positions cannot overrule receiver underflow.
- **Alignment** estimates file-coordinate lag and relative clock slope from
  accepted high-confidence windows. Repetitive tones and silence are marked
  ambiguous. Alignment does not establish physical end-to-end latency.
- **Lifecycle results** preserve 20/20 startup requirements, the original
  full-window policy, and at most two silent first 10 ms slices. Missing
  counters or raw traces remain incomplete evidence.
- **Identity** in a comparison manifest is declared metadata. Match it with
  separately verified build receipts, board identity and physical capture
  receipts. The evaluator cannot authenticate an attached device.

The original R26 series must continue to report 15/20 original startup passes
and 19 silent first slices. A capture with known missing source frames remains
adverse even if a concealment method makes it sound smoother.

## Comparison manifest

Paths are relative to the manifest. Use matched material, duration, independent
clock population, network settings, USB prefill and host configuration.

~~~json
{
  "schema": "widac-recording-comparison-input-v1",
  "candidates": [
    {
      "label": "R28-equivalent reference",
      "wav": "reference/sink-capture.wav",
      "trial": "reference/trial-receipt.json",
      "identity": {"profile": "original", "source_commit": "REPLACE", "app_sha256": "REPLACE"}
    },
    {
      "label": "Selected experimental candidate",
      "wav": "candidate/sink-capture.wav",
      "trial": "candidate/trial-receipt.json",
      "series": "candidate/series-summary.json",
      "latency": "candidate/latency-observations.json",
      "identity": {"profile": "REPLACE", "source_commit": "REPLACE", "app_sha256": "REPLACE"}
    }
  ]
}
~~~

Only include files that actually exist. For physical latency, use the
`widac-latency-observations-v1` schema documented in the source and include the
common-clock or independently calibrated clock relationship, its uncertainty
and the evidence that establishes it. Unsynchronized timestamp subtraction is
reported as uncalibrated. No automatic candidate ranking is performed.

## Reproduce the portable build

~~~text
python -m pip install -r experiments/widac/audio-udp/tools/requirements-evaluator-build.txt
python -m PyInstaller --noconfirm --clean --onedir --name WiDAC-Evaluate experiments/widac/audio-udp/tools/evaluate_gui.py
~~~

Build on Windows for a Windows executable. Python/NumPy/PyInstaller are build
dependencies, not required on the user's PC when using the complete artifact.

# Build and host checks

These commands compile or inspect source without opening serial ports. They do
not install firmware, provision credentials or start RF transmission. Use a fresh
output directory for each source/toolchain snapshot and retain the exact command,
commit, dirty status, compiler and image SHA256 before a physical experiment.

## Host models

From the checkout root on Linux/WSL with a C++17 compiler:

```sh
mkdir -p .pio
g++ -std=c++17 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer experiments/sdr/protocol.cpp experiments/sdr/test_protocol.cpp -o .pio/sdr-model-test
.pio/sdr-model-test
.pio/sdr-model-test --low-sps-tests
g++ -std=c++17 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer -DGRIM_PERF_AUDIO_CORE_STANDALONE=1 -Isrc src/perf_audio_core.cpp tools/perf/test_audio_core.cpp -o .pio/audio-core-test
.pio/audio-core-test
```

On Windows, use `wsl.exe -e` and `/mnt/c/...` paths for that Linux executable.
The [protocol document](../experiments/sdr/PROTOCOL.md) describes `--emit`,
`--model` and `--demod-i8`. Its original checkout-specific example paths are
historical; substitute this checkout and preserve the new executable hash.
Do not substitute a new binary hash into an old measurement manifest.

Python 3.12+ host tooling:

```powershell
python -m pip install -r tools/perf/requirements.txt
python -m pip install -r tools/perf/analysis-requirements.txt
python tools/verify_record.py
python -m unittest discover -s tools/perf -p 'test_sdr_*.py'
python -m unittest discover -s tools/perf -p 'test_audio_mvp_simulate.py'
```

Probe-specific host checks are documented in each target README. They exercise
actual extracted bodies or bounded serializers with fakes; they are not physical
USB, RF, calibrated temperature or timing measurements. No hardware harness is
run automatically by test discovery.

The frozen S3 fast/source-integrity implementation has additional host checks:

```powershell
python experiments/sdr-metal/tx-s3/test_fast_loop.py
python experiments/sdr-metal/tx-s3/test_source_integrity.py
python experiments/sdr-metal/tx-s3/test_output.py
python experiments/sdr-metal/tx-s3/test_output_bounds.py
```

These wrappers use a native or WSL compiler. Build the independent schedule
oracle on Linux/WSL with the same sanitizer flags:

```sh
g++ -std=c++17 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer experiments/sdr-metal/tx-s3/test_fast_schedule.cpp -o .pio/fast-schedule-test
.pio/fast-schedule-test
```

For offline native demodulation, follow the
[input integrity and fixed-trial contract](../tools/perf/SDR-METAL-DEMOD.md).
The default expected model executable hash identifies the retained original
Diviner v3 ELF. A fresh host build needs its own explicitly supplied hash and
receipt. It cannot be silently substituted for that historical executable.

## ESP-IDF targets

Install ESP-IDF 5.5.5 at exact commit
`b774170ff46c393eeb5e495ea37936038d3f4f4f`, with the matching tools/Python
environment. The private PHY ABI and register assumptions are pinned to this
SDK and the target chip; other SDK releases are not interchangeable.

```powershell
./experiments/sdr-metal/tx-s3/build.ps1 -IdfRoot C:/path/esp-idf-v5.5.5 -IdfToolsRoot C:/path/idf-tools-v5.5.5 -OutputRoot C:/path/new-widac-build/tx-s3
./experiments/sdr-metal/rx/build.ps1 -IdfRoot C:/path/esp-idf-v5.5.5 -IdfToolsRoot C:/path/idf-tools-v5.5.5 -BuildDirectory C:/path/new-widac-build/rx
./experiments/sdr-metal/tx/build.ps1 -IdfRoot C:/path/esp-idf-v5.5.5 -IdfToolsRoot C:/path/idf-tools-v5.5.5 -OutputRoot C:/path/new-widac-build/tx-classic
```

The original continuous-IQ receiver needs a clean upstream esp-sdr checkout at
`3ab3b65bb62f2d9427ee33c2c3b627427e729294` and initialized esp-dsp submodule
`a53a0756833c045311ea1d79a2badf495cdfde4c`. Invoke
[experiments/sdr/build.ps1](../experiments/sdr/build.ps1) with explicit SDK,
upstream and fresh output roots. The preparation receipt preserves all edits
and resulting file hashes, including upstream license files.

Build receipts include current repository identities. A WiDAC build therefore
gets a WiDAC source identity, even when its files were imported byte-for-byte;
the historical physical image retains its original Diviner identity.

## Updating the record

`tools/import_diviner_snapshot.py --source-checkout PATH --revision FULL_COMMIT`
copies only the focused tracked-source allowlist and local Python dependency
closure. It reads Git objects, not mutable worktree files, and refreshes the
source manifest. Review the resulting diff, license notices and cohort labels.
Evidence is separately frozen with exact bytes/checksums and source origins.
The source verifier checks imported bytes against those manifests; it does not
establish where or whether firmware ran.

The recorded evidence publication is
`28aa418c4b809a284cfbd298fe07fd35913ceea9`. Additional closed report/receipt
basenames can be supplied with repeated `--extra-file`; these require a commit,
so an active follow-up cannot be imported by that path. To reproduce the exact
selection, use the basenames listed by `provenance/evidence-snapshot.json`.
Imported original Markdown keeps its original bytes and relative link context;
the manifest records the resolved canonical URLs and Git objects checked in
the publication tree. WiDAC's own index links omitted large artifacts upstream.

Append a later closed cohort with `--extra-only`, repeated `--extra-file` and
its own `--manifest-name fan-evidence-snapshot.json`, for example. This preserves the
earlier publication manifest and imported result bytes. The verifier checks
all cohort evidence manifests together with the original source snapshot.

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

## Independent WiDAC qualification

CI uses a full Git checkout to retain the immutable research baseline. The
foundation workflow runs host tests, sanitizers, provenance tests and isolated
ESP-IDF builds. Its firmware artifacts are build evidence only, not physical
qualification or flash authorization.

Run `python tools/verify_record.py --git-ref HEAD` to verify committed record
bytes; use `--index` for staged bytes or no flag for the working tree. For
append-only enforcement against previously accepted evidence, add
`--protect-ref main` (or the precise prior accepted commit). CI checks the
protected base of pull requests. A full clone is required; do not squash away
the historical baseline commit.

## Updating the record

The original source import and evidence were frozen at WiDAC commit
`d14b172dc0c1e7890b92fce5e4be012612f34ed5`. The original source manifest
remains unchanged and verifies the original Git objects, even when the active
source tree evolves. Active firmware is identified by its own Git commit,
dirty state and source/build artifact hashes. `import_diviner_snapshot.py`
is a historical bootstrap tool; it refuses to re-import over an existing
record. Do not use it to update active firmware.

Append a closed new Diviner publication with explicit names and its own
manifest:

```sh
python tools/import_closed_evidence.py --source-checkout /path/to/diviner \
  --publication-revision FULL_COMMIT --extra-file NEW-RESULT.json \
  --manifest-name new-cohort-evidence-snapshot.json
```

The importer reads exact Git objects and preflights the entire cohort. It
never overwrites an existing file or manifest. Exact re-imports are no-ops.
It uses exclusive same-filesystem file creation, publishes the manifest last,
and rolls back newly created files on caught failures. It requires a local
filesystem supporting hard links (such as NTFS/ext4). A hard process kill or
power loss may leave a lock and unpublished files: inspect the worktree and
compare against the proposed cohort before removing only unpublished files
and the stale lock. Do not remove or replace previously recorded evidence.
Commit the new cohort as one Git commit.

## Optional raw archive verification

The [evidence index](../evidence/README.md) lists the immutable upstream
archive links, byte counts and SHA-256 values. Download the original archive
from its pinned GitHub page (Download raw file), then verify offline:

```sh
python tools/verify_archive.py /path/to/PHYSICAL-CAPTURES-METAL-FAST.zip
```

This checks archive identity, not inner analysis correctness or RF origin.
The original archives remain in Diviner; keep access to the pinned Git
objects. No archive is extracted or flashed by this command.

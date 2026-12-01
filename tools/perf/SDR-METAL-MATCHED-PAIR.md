# Matched 4.416/8.832 Mbaud SDR-metal experiment

This builder creates one deterministic 48 kHz, four-channel, OSR16/P256 PDM
source ring and an alternating plan with one finite exposure at 4.416 Mbaud and
one at 8.832 Mbaud per pair. Both baud conditions upload the same bytes. The
8.832 Mbaud condition is a raw framed-stream rate comparison; it is not a
same-audio-rate 48 kHz comparison. The builder opens no serial ports, changes no
firmware and does not authorize RF.

The default is 20 pairs (40 exposures), 32 source frames, seed 23063, stream ID
1. Pair order alternates which baud goes first. Each exposure uses direct PHY,
2433 MHz, −80 kHz, RX gain index 40, nominal 80 MS/s, a 16,380-word/204.75 µs
receiver aperture, 500 ms arm delay, one RX snapshot, and a one-second fast TX
window. The fast OOK path uses backoff0 (96 quarter-dB) as its single on-level
and gates that tone on/off; backoff1 is not a second OOK level (it applies to the
ASK backend). IRQ masking and trace observation are off. These are explicit
comparison settings, not a calibrated RF power or clock claim.

## Build a source and plan

Build the pinned host core using the command in
[`protocol-manifest-metal.json`](../../experiments/sdr/protocol-manifest-metal.json).
Then, from the repository root:

```powershell
python tools/perf/sdr_metal_matched_pair.py build `
  --core .pio/sdr-model-test-metal `
  --output evidence/sdr-metal-matched-4416-8832-20261130
```

The default core hash must match the protocol manifest. Use `--wsl` when the
core is a WSL executable. A locally rebuilt core can differ bytewise from the
manifest's historical GCC executable; in that case calculate the exact local
ELF SHA-256 and pass it explicitly as `--expected-core-sha256 <sha256>`. The
bundle receipt records that override. Use the same SHA with the demodulator's
`--core-sha256` option. The output directory must not already exist. Build a
different number of pairs only with an explicit `--pairs N` (1–20); the
receiver harness supports at most 20 repetitions, so this builder expands each
exposure into an ordered workload instead.

Review the generated `plan.json`, `stimulus-manifest.json`, and
`bundle-receipt.json` before any physical capture. Check them offline with:

```powershell
python tools/perf/sdr_metal_matched_pair.py validate `
  evidence/sdr-metal-matched-4416-8832-20261130
```

The plan has 40 explicit workloads at the default. Each adjacent pair shares
the exact packed symbol file, reference PCM, boxcar PCM, generator metadata and
hashes; only its baud and position/name differ. The harness's general
`sdr_metal_capture.py plan --with-tx` command is only a scaffold and does not
make this paired schedule automatically.

## Physical capture

Use only after the exact S3 TX and RX profiles/images have been independently
identified and the physical RF run is authorized. The single-RX harness needs
one TX and one RX. `sdr_metal_dual_capture.py` observes both receivers but
requires three compatible targets.

```powershell
python tools/perf/sdr_metal_capture.py capture `
  --identities C:/private/metal-identities.json `
  --plan evidence/sdr-metal-matched-4416-8832-20261130/plan.json `
  --output evidence/physical/sdr-metal-matched-4416-8832-20261130 `
  --rf-authorized
```

The identities file is private and should remain outside Git. The capture
harness verifies runtime identity, image hashes, source receipts, TX output,
native IQ CRCs, canaries and hardware register restoration. Keep its raw files
and `artifact-hashes.json` unchanged.

## Offline decode and reporting

Use the same pinned OSR16 protocol core for batch demodulation:

```powershell
python tools/perf/sdr_metal_demod.py `
  evidence/physical/sdr-metal-matched-4416-8832-20261130/results.json `
  --stimulus-manifest evidence/sdr-metal-matched-4416-8832-20261130/stimulus-manifest.json `
  --core .pio/sdr-model-test-metal --core-sha256 66b8c312f72ed7b6e00b235347024b048a9bd483342e307b7386d30bf938fd8d `
  --wsl --output evidence/derived/sdr-metal-matched-4416-8832-20261130
```

The hash above is the local GCC 13.3 build used for the prepared bundle. If
using the historical manifest core instead, use that executable's verified
hash consistently in both bundle validation and demodulation; never substitute
a hash from a different compiler build. The demodulator emits per-exposure rows,
so summarize by baud and pair ID before comparing conditions.

For each baud, summarize attempted and acquired exposures, exposures with at
least one matching source frame, all decoded known frame instances, unique
source sequences, matched payload bits, payload bit errors and conditional BER.
Report no matching frame as unknown BER. Preserve the decoder's
all-known-frame and unique-sequence counts separately. Do not call window/frame
yield a packet-loss fraction: RX apertures and TX clocks are unsynchronized,
frames can be cropped, and the payload has no CRC/FEC.

Minimum evidence is the immutable plan and bundle receipt, private identity
inputs retained privately, exact TX/RX source and image hashes, generated
source/PCM hashes, captured `results.json` and all raw native snapshots/logs,
capture `artifact-hashes.json`, pinned demodulator-core hash, demodulated frame
JSONL, `decoded-summary.csv`, `frames.csv`, `trials.csv`, and analysis manifest.
Keep software word rate, matching-header window yield, conditional payload BER,
and recovered effective-audio-rate as distinct measurements. A successful
offline plan build is only stimulus preparation, not a radio result.

If the paired run shows a clean 4.416 Mbaud control but weak 8.832 Mbaud
recovery, a falsifiable middle-point follow-up is 6.624 Mbaud with the same
OSR16 source, image pair, RF settings, aperture and 20 exposures. Predeclare a
useful result as at least 18/20 acquired windows with a matching frame, at least
5,000 known payload bits compared, and conditional BER below 5%; otherwise
reject this setup's middle-rate operating point without claiming a general PHY
ceiling. Separately, use an OSR32 source to test whether 8.832 Mbaud can retain
the original 48 kHz effective audio rate.

Run deterministic offline fixtures, without hardware:

```powershell
python -m unittest discover -s tools/perf -p test_sdr_metal_matched_pair.py -v
```

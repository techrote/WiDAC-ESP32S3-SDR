# WiDAC adaptive wireless audio 002 — comparison contract

Status: Experimental / Draft / HOLD. Declared before selecting new candidates,
2026-12-11 UTC. Hardware and RF operation are outside this cloud mission.

## Source and controls

The authenticated starting point is PR #4,
`b25f119bd4fc1626cc2ff668a081d4f9e6422ccf`, tree
`612647c0013ed0623b7f7de133bf0ad748f9b90c`. PR #3 remains at
`1cb5c3962f6dcf3f1f817ab7b3b82b2b290d748d`. Their live heads were refreshed at
intake. Work is isolated on `renaissance/adaptive-wireless-audio-002`.

Retain the original ring, clock-v2 ring and jitter cores unchanged as controls.
The original profile means the R28-equivalent production implementation with
legacy ASRC; it does not mean removing R18–R28 diagnostic fixes. Historical
source commits remain reproducible through Git. Default paired network, wire
format, PCM16 stereo 48 kHz UAC2 descriptors, Reports 1–8 and microphone FIFO
prefill remain controls. R27 no-prefill is a separate experimental variable.

The source-baseline matrix additionally retains the initial WiDAC prototype,
`35303489882098e4fca4255c27554f88babf0afe`, tree
`7b56988c4b0cf3d3e9cda8b447edb1dd37b1ec1b`, and its original RX/TX images.
This historical original, the exact R28 checkpoint and exact predecessor
clock-v2 are distinct archived controls. The modern `original` selector is
R28-equivalent and is labelled that way in new comparisons. The first prototype
has older diagnostics/pairing; do not present it as a drop-in matched R18 pair.
Authenticated asset identities are in `historical-assets.json`; byte recovery
has its own receipt and cannot be inferred from a release label.

Three actual specialists own isolated worktrees: clock/DSP, transport and
USB/firmware. The parent owns integration laboratories, Windows evaluation,
CI, intake, selection, delivery and physical handover. No specialist may spawn
additional agents, overwrite another worktree or publish the physical branch.

## Independent factors

Compare original, clock-v2, improved estimator, resampler, jitter, lifecycle,
USB demand service and integrated profiles. Run single-factor comparisons
before interpreting integrated results. Keep the ring's pre-read target fixed
for each profile; adaptive transport controls packet reserve, not ASRC rate.
Rate-observer input must use monotonic source-frame and USB-output frontiers,
not a packet scheduler clock presented as a host clock. Freeze or invalidate
observations at lifecycle boundaries and discontinuities.

Packet reserve experiments use 1/2/4/8 packets (5/10/20/40 ms at 240 frames).
Report total queue and ring residence, not just the nominal reserve setting.
Higher latency cannot by itself establish a better candidate.

## Comparison populations

- Reproduce the complete predecessor: 15 one-hour ring cases and nine
  30-minute pipeline cases, exact shared C cores and original seeds.
- Independent source, sender, receiver and host clocks: include +200/-200 ppm,
  opposite sign, zero, demanding bounded offsets and time-varying drift.
- Fixed seed matched populations for no loss, jitter, correlated stalls,
  packet loss/duplicate/reorder, sender/receiver restart, sequence/time wrap,
  scheduling stalls and endpoint lifecycle. Retain a failed negative control.
- Multi-hour virtual-clock cases exercise rate quantisation and finite queues.
  Event simulation is explicitly distinct from elapsed board operation.
- Actual fixed-point kernels against independent double-precision references:
  impulses, alternating extrema, DC, ramps, swept tones, multitone, stereo and
  intelligible speech where an authenticated source/generator is available.
- Production UAC source fixtures inject pending-block service, partial FIFO
  writes, full FIFO, stop/start during callbacks and generation changes.
- Linux and Windows host CI; exact pinned ESP-IDF 5.5.6 target builds. Record
  compiler command flags, configuration, source/tree, ELF and image hashes.

## Required accounting and observations

Distinguish source starvation, network absence, late/rejected packets, queue
discard, ring starvation, concealed source frames, deliberately emitted zeros,
USB pending-block discard, FIFO starvation and host position faults. A WAV
zero run alone is not evidence of loss: valid material can be silent. ASRC
changes sample correspondence, so bit mismatch is not a packet-loss oracle.

For latency and occupancy retain median, p95, p99 and maximum plus sampled time
series. Distinguish simulated queue residence, uncalibrated file alignment and
physically measured latency. Recovery is measured from the last impairment to
the first stable interval under an explicitly recorded rule. CPU benchmarks on
a cloud host are host evidence; target instruction/section size is build
evidence. Neither establishes ESP32 real-time deadlines.

Separate algorithm numerical error from filter reconstruction error. Record
clipping, passband gain, delay, high-frequency error and stereo coherence.
Concealment always retains missing-source counters and cannot turn a strict
continuity failure into a delivery pass. Additional fades are quality options.

## Selection and historical gates

Select only implemented, built profiles. Reject memory corruption, unbounded
queues, counter conservation violations, stale-generation publication or
unexplained missing-frame accounting. For matched clean cases, avoid regression
against clock-v2 in hard zeros, rejects and memory. Evaluate fault resilience
jointly with latency, resource cost and quality rather than declaring one
universal winner. Preserve inferior and failed alternatives in the report.

Original R26 full-window FAIL, 15/20 startup passes, 19/20 silent initial slices
and 347 hard-zero frames remain historical adverse evidence. Do not reinterpret
them as a pass. R27 still requires no more than 2/20 silent first 10 ms slices,
all cycles passing the unchanged startup policy, and no new steady-state,
USB/host/FIFO/network faults. A profile-specific expected ring target is declared
before capture and bound to the build; first-read occupancy must still meet that
exact target. Do not relax the original 960-frame default or startup exclusions.

No physical acceptance, full-duplex qualification, automatic merge or release
promotion follows from the cloud gates. The physical campaign begins with the
existing authorized R27/R28 investigation, then matched reference/candidate
comparisons using explicit board identities and original port exclusions.

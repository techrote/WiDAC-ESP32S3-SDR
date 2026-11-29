# Prototype inventory

| Prototype | Implementation | Execution / evidence status |
| --- | --- | --- |
| Greenfield framing and sigma-delta TDM | [protocol.h](../experiments/sdr/protocol.h), [protocol.cpp](../experiments/sdr/protocol.cpp), [wire definition](../experiments/sdr/PROTOCOL.md) | Portable C++; deterministic source, frame encoder, host OOK/FSK model and batch demodulator. Real OOK frames observed, using separately identified TX/RX images. FSK is a model mode, not a physical FSK result. |
| Initial classic ESP32 TX | [tx_probe.c](../experiments/sdr/tx/main/tx_probe.c) | Finite tone/API and RAM-helper stimulus; original physical source `bb34b3c27c4c8388956bb05a8a5280d7a2c687a2`. |
| Continuous IQ RX preparation | [prepare_rx.py](../experiments/sdr/prepare_rx.py) | Separate licensed upstream receiver, bounded spectrum workspace, owner NVS erase removed; physical captures were host-streamed IQ, with explicit USB losses. |
| Isolated classic TX | [classic probe](../experiments/sdr-metal/tx/README.md) | Separate headless app, preallocated timing data and finite gated/ASK/API/RAM experiments. Its source is available; the three-S3 cohort is not a physical execution of this classic target. |
| Isolated S3 TX | [S3 probe](../experiments/sdr-metal/tx-s3/README.md) | Recorded `3b4161` image used direct PHY and gate/API/RAM tests. The later `e8b4c8a` physical cohort closes 78 finite TX windows with checked USB and source-integrity receipts, including 56 applicable fast-clock receipts. |
| Fast paced S3 TX | [rational-clock contract](../tools/perf/SDR-METAL-FAST.md), [schedule helper](../experiments/sdr-metal/tx-s3/main/fast_schedule.h) | IRQ-enabled, trace-free IRAM loop preserves source-word order. Physical software pacing is near target through the tested 8.832M framed setting, with one 50-word target tail; overloaded requests plateau near 9.881M writes/s. This is software execution evidence, not RF payload capacity. |
| TX source-buffer integrity | [checkpoint contract](../tools/perf/SDR-METAL-SOURCE-INTEGRITY.md) | All 78 new TX windows pass independent packed/word/applicable-delta mappings and startup/loop/teardown checkpoints. Checkpoint CRCs do not exclude transient changes or attest the physical waveform. |
| Native S3 RX snapshots | [snapshot probe](../experiments/sdr-metal/rx/README.md) | Native I10/−Q10 plus metadata, 16,380 words, nominal 16/40/80 MS/s. Recorded `3b4161` results used WiFi_NULL; both later `e8b4c8a` RX use the direct receive-enable path without that fallback. Their finite acquisition and deferred-export costs remain distinct from continuous capture. |
| One TX / two independent receivers | [dual capture](../tools/perf/SDR-METAL-DUAL.md) | Finite exposures, exact source/image identities, strict TX terminal and RX body/CRC/canary checks. Failed USB/TX records stay failed. |
| Native/envelope analysis | [metal analysis](../tools/perf/sdr_metal_analyze.py), [envelope policy](../tools/perf/SDR-METAL-ENVELOPE.md) | Offline transforms of retained native words. Nominal-clock spectra and code power are not calibrated RF power or a bandwidth limit. |
| Native framed demodulation | [demodulator](../tools/perf/sdr_metal_demod.py), [selection policy](../tools/perf/SDR-METAL-DEMOD.md) | Exact committed copy of the `7143b8ff…` tool used for the recorded `3b4161` native-IQ analyses. Fixed declared clock trials; candidate selection uses matching headers/configuration then training fit, never payload BER or quality. |
| Tiny digital PCM / packetized PDM core | [perf_audio_core.h](../src/perf_audio_core.h), [core](../src/perf_audio_core.cpp), [host tests](../tools/perf/test_audio_core.cpp) | Portable CRC/framing, fragmentation, bounded receive assembly/playout and concealment, plus continuous-bit impairment models. Actual ESP-NOW integration remains in Diviner. Packetized PDM is not continuous SDR. |
| WiDAC USB-to-Wi-Fi-to-USB audio bridge | [audio-UDP specimen](../experiments/widac/audio-udp/README.md) | Independently buildable ESP32-S3 UAC2 source/sink; fixed 5 ms CRC-protected PCM16 UDP frames, bounded reorder/concealment, independent clock servos and Windows endpoint/tone/HID tools. R4 TX and R7 RX are installed. A post-reset 10 s exclusive tone capture has stable tone and clean host continuity, with no sequence faults in its measured window, but one 10 ms capture-start underflow keeps strict outcome FAIL. Matched 60 s idle HID measurement still finds packet loss at the receiver (156 missing, 37 future, five resynchronizations) despite only 12 sender ENOMEM errors. A channel-1 TX image is build-qualified; its physical comparison against channel 6 is pending. Draft/HOLD; ordinary Wi-Fi audio only, not raw SDR or RF-modulated payload. |

The complete ESP-NOW firmware integration remains linked to
[its original source](https://github.com/techrote/cyd-diviner/blob/9ce79786cd826c5eabf375ef301b3320a6b23d1f/src/perf_audio_mvp.cpp)
and [method](https://github.com/techrote/cyd-diviner/blob/9ce79786cd826c5eabf375ef301b3320a6b23d1f/tools/perf/AUDIO_MVP.md).
It uses synthetic PCM16 broadcast, no application retransmission, local deadline
drops and concealment. Local admission age does not bound an already queued
driver packet's over-air age. It adds no microphone, DAC or synchronized physical
latency measurement. This record copies its reusable portable core, not Diviner's
ordinary application or radio ownership integration.

## Wire and reconstruction contract

The custom SDR frame is 32 alternating training symbols, a 32-bit sync word,
six header bytes and 128 or 256 raw payload bits: 240 or 368 symbols total.
The header has CRC8; payload CRC, FEC and ARQ are absent. Configurations declare
1/2/4 subchannels and OSR 4/8/16/32. Independent first-order sigma-delta state is
interleaved by source frame, OSR tick, then channel. Boxcar reconstruction accepts
bit errors and coarse low-OSR distortion deliberately.

Required NRZ baud is `source_rate × channels × OSR × frame_symbols / payload_bits`.
A header's source rate is not the measured effective playback rate. Replaying a
precomputed ring faster does not establish live generation at that rate. Frame
gaps need a future streaming clock/buffer/erasure policy; batch concatenation is
not an implemented continuous audio output.

## Current source freeze and closed physical follow-up

The current source snapshot is Diviner commit
`e8b4c8a9f5073db86706f9cebbaefb0476549ef6`, following fast/source-integrity
commit `b33e512` and adding the native framed host demodulator. Every copied
file came from that immutable Git tree, not a changing worktree. The host
demodulator's full SHA256 is
`7143b8ffd4bc1397d15187eed4ecde51a090a9c383ce624600ac441133c8ab3f`,
matching the original analysis receipts.

The separately approved fast/source-integrity/receive-enable follow-up is closed.
Its 78 finite shared TX windows and 18 receiver-only windows retain two independent
RX bodies each, plus exact image/flash/source proofs and a separate temperature
ledger. Old result tables retain their original scopes; new findings are not
pooled into them. The [initial host check record](../evidence/record-host-checks.json)
identifies the earlier `9ce7978` snapshot; the
[frozen-source update checks](../evidence/record-host-checks-e8b4c8a.json) identify
the current one.

At the `28aa418c` publication snapshot, COM22/COM23 were restored to the previously approved `ad9cbfd`
kernel/audio profile and verified idle. COM13 retains the requested `e8b4c8a`
TX image, radio idle. The CYD was unchanged by this final S3 phase and was
disconnected at handoff. See the exact restoration receipt in the evidence index.
The separately published [fan-assisted repeat](FAN-REPEAT.md) then completed six
windows and a renewed verified audio restoration. It records a changed 8.832M
header outcome on RX2 with 25.52% conditional payload errors; the older snapshot
is retained. There is no remaining hardware action pending in this record.

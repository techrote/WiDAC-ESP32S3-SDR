# Prototype inventory

| Prototype | Implementation | Execution / evidence status |
| --- | --- | --- |
| Greenfield framing and sigma-delta TDM | [protocol.h](../experiments/sdr/protocol.h), [protocol.cpp](../experiments/sdr/protocol.cpp), [wire definition](../experiments/sdr/PROTOCOL.md) | Portable C++; deterministic source, frame encoder, host OOK/FSK model and batch demodulator. Real OOK frames observed, using separately identified TX/RX images. FSK is a model mode, not a physical FSK result. |
| Initial classic ESP32 TX | [tx_probe.c](../experiments/sdr/tx/main/tx_probe.c) | Finite tone/API and RAM-helper stimulus; original physical source `bb34b3c27c4c8388956bb05a8a5280d7a2c687a2`. |
| Continuous IQ RX preparation | [prepare_rx.py](../experiments/sdr/prepare_rx.py) | Separate licensed upstream receiver, bounded spectrum workspace, owner NVS erase removed; physical captures were host-streamed IQ, with explicit USB losses. |
| Isolated classic TX | [classic probe](../experiments/sdr-metal/tx/README.md) | Separate headless app, preallocated timing data and finite gated/ASK/API/RAM experiments. Its source is available; the three-S3 cohort is not a physical execution of this classic target. |
| Isolated S3 TX | [S3 probe](../experiments/sdr-metal/tx-s3/README.md) | Actual `3b4161` image used direct PHY and gate/API/RAM tests. The copied `9ce7978` source contains a newer checked USB serializer, not physically validated in the initial cohort. |
| Native S3 RX snapshots | [snapshot probe](../experiments/sdr-metal/rx/README.md) | Native I10/−Q10 plus metadata, 16,380 words, nominal 16/40/80 MS/s. Physical `3b4161` results used WiFi_NULL. The copied later direct receive-enable change is separate and unexecuted. |
| One TX / two independent receivers | [dual capture](../tools/perf/SDR-METAL-DUAL.md) | Finite exposures, exact source/image identities, strict TX terminal and RX body/CRC/canary checks. Failed USB/TX records stay failed. |
| Native/envelope analysis | [metal analysis](../tools/perf/sdr_metal_analyze.py), [envelope policy](../tools/perf/SDR-METAL-ENVELOPE.md) | Offline transforms of retained native words. Nominal-clock spectra and code power are not calibrated RF power or a bandwidth limit. |
| Tiny digital PCM / packetized PDM core | [perf_audio_core.h](../src/perf_audio_core.h), [core](../src/perf_audio_core.cpp), [host tests](../tools/perf/test_audio_core.cpp) | Portable CRC/framing, fragmentation, bounded receive assembly/playout and concealment, plus continuous-bit impairment models. Actual ESP-NOW integration remains in Diviner. Packetized PDM is not continuous SDR. |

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

## Pending implementation updates

Native framed demodulation tooling and an S3 paced TX loop designed to retain
every source word are being finalized in the original mission. They are not
copied from a changing worktree. A later import must pin their final source,
host checks, images and separate physical cohort. No test of the older loop is
evidence that the new loop or receive-enable path works on hardware.

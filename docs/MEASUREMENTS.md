# Physical measurements and their limits

## Closed fast/direct-PHY follow-up

These findings are frozen at Diviner publication `28aa418c4b809a284cfbd298fe07fd35913ceea9`.
The later owner-requested [fan-assisted repeat](FAN-REPEAT.md) is closed under its
own publication pin. Its changed outcome is kept separate from the findings below.

The later owner-approved three-S3 campaign uses Diviner source
`e8b4c8a9f5073db86706f9cebbaefb0476549ef6`. Its TX image SHA256 is
`afe172501b293606c1b5f032d6b27c338d9bc2a19e8b881cab67abcff70fc567`;
both RX images are
`0aaeb8660fab2877d6735c2ae06445c04ac40d0337ba7b8a63377278894016c4`.
These identify the executed original images, not a rebuild from WiDAC.

| Actual follow-up observation | Result | Scope / limit |
| --- | --- | --- |
| Closed acquisition | 78 shared finite TX windows (3 smoke, 42 rate, 21 framed, 12 compatibility) plus 18 receiver-only reference windows; two independent receivers, 192 retained native bodies. | One shared TX is counted once. Firmware reports 534 snapshot completions because no-export benches repeat; unretained waveforms are not extra analyzed observations. |
| Source/output/clock proof | All 78 TX windows pass the checked serial and source-buffer contract; 56 have applicable fast-clock receipts. Both RX use direct PHY and verified gain preparation without WiFi_NULL fallback. | CRC checkpoints, driver acceptance and register readback establish their own boundaries, not continuous integrity, physical RF edges or RF cessation. |
| Fast software pacing | Near-target writes through the tested 8.832-million/s framed setting; one 8.832M repetition completes 8,831,950 words, leaving a 50-word target tail. Alternating requests of 12–240M plateau near 9.881M writes/s. | Source order is retained; overload slows output or leaves a finite tail. The approximately 5.7 ppm tail in that repetition remains disclosed. This is the tested loop/context, not the PHY ceiling. |
| Received alternating envelope | Both receivers show the expected power-envelope periodicity through the tested 8M alternating setting. | Nominal receiver clocks, finite FFT windows and heuristic edge qualification apply. Envelope periodicity is not decoded bit throughput or calibrated jitter. |
| Four-channel 48 kHz / OSR16 / P256 at requested 4.416 Mbaud | Matching headers in all three windows on each RX; RX1 53/3,072 payload errors/bits (1.725%), RX2 41/2,816 (1.456%). | Conditional known received sequences: 12/11 unique frames summed across snapshots, only 48/44 reconstructed source samples per channel. Finite precomputed replay, not continuous live 48 kHz audio. |
| Four-channel 48 kHz / OSR32 / P256 at requested 8.832 Mbaud | No matching headers in three snapshots on either RX; source/CRC contract passes. | Payload BER/fidelity remain unknown. This is the complete source/receiver/decoder context's outcome, not an ultimate RF bandwidth limit. |
| Receiver reference | No-export effective word rates about 7.406/10.266/11.789Mwords/s at nominal 16/40/80 MS/s. Exported loop medians are about 264 ms on RX1 versus 79.5–80.5 ms on RX2. | Includes safeguard/setup/check costs and, for exported loops, deferred CRC/format/USB/host drain. Gaps remain; this is not continuous capture or a board-brand comparison. |
| ASK/masked compatibility | All 12 windows complete; six masked cases retain 2,988 segment records with zero dropped. | CPU mask/gap brackets include their documented entry/exit/IRQ scope; not physical RF jitter or a general USB guarantee. |

Full case distributions and accepted/missing-header domains are retained in the
[evidence index](../evidence/README.md). The frozen decoder/core identities and
selection policy are unchanged; payload BER and PCM quality do not choose the
clock trial. An 83.333 µs nominal frame at 4.416 Mbaud is serialization arithmetic,
not measured source-to-sink audio latency.

## Initial physical metal cohort

The initial physical metal firmware is Diviner source
[`3b4161fbcbd6832264019aa3a4fb993a85798857`](https://github.com/techrote/cyd-diviner/commit/3b4161fbcbd6832264019aa3a4fb993a85798857).
TX S3 image SHA256 is
`d04e2792b42f53412b1d7e98eb2a1f52c5bc1fa5c22a9d3092498e8ddf5cdd45`;
both RX image hashes are
`468c2187cc447510561038212539fdbeab3a95298024d412c13db2e6b2d85e7e`.
These are original images, not builds from this WiDAC checkout.

| Actual observation | Result | Scope / limit |
| --- | --- | --- |
| Initial classic-to-S3 custom framing | At 23 kbaud, stereo 2 kHz/OSR4/P256, each of three repetitions recovered 15/16 frames and 0/3,840 compared payload errors. | Missing sequence 0 separate; selected received payload domain, finite synthetic source and host reconstruction. |
| Native RX trigger→completion | Approximately 1,025.5 / 411.2 / 206.2 µs at nominal 16/40/80 MS/s, 16,380 words. | Hardware dump done observed by CPU; clock uncalibrated, finite aperture, not continuous streaming. |
| No-export snapshot loop | Approximately 2.212 / 1.595 / 1.389 ms per snapshot, or 7.41 / 10.27 / 11.79 million words/s effective loop throughput. | Includes sentinel fill/check and safeguards. Aggregate noncapture cost is not isolated sentinel cost. |
| Deferred 65,520-byte export | Approximately 264 ms on COM22 versus 83 ms on COM23 in this cohort. | Transport/capture context unresolved; not a board-brand causal conclusion or RF deadtime-only measurement. |
| Paced generic TX | Near 1 Mbaud is achieved; above it, ~0.862–0.876 million stores/s with many skipped source slots. | Software benchmark loop limit. Source skipping changes the waveform; requested baud is not achieved payload rate. |
| Unpaced minimal TX | 11,366,485–11,366,516 stores/s; received envelope component 5.719–5.724 MHz on stronger receiver. | About 21.115 CPU cycles/write including loop/control/interrupt cost. Only 1/3 initial snapshots passes the declared robust two-level gate; not decoded 11 Mbit/s. |
| Native framed 552 kbaud | COM22: headers in all 3 windows, 4 payload bit errors / 768 compared bits. | Conditional selected frames, cropped ~0.205–1.024 ms observations; not a packet-loss or sustainable audio result. |
| Native framed 1.104 Mbaud | Headers in all 3 windows on both RX; COM22 6/1,280, COM23 39/1,792 bit errors. | Same conditional scope; actual generic loop pacing has skips. Some exact payloads, some errors. |
| Native framed 2.208 Mbaud paced | No matching headers in the original cohort. | Payload BER and fidelity remain unknown. Generic TX software overload prevents treating this as the radio's limit. |
| Native unpaced framed trials | Some matching headers, selected payload BER around 25–35%. | Header acquisition alone is not clean multichannel audio. Fixed clock trials retained; no payload-based clock selection. |
| Swapped receiver positions | Header-bearing windows COM22 18→13/30, COM23 5→16/30; median native code power COM22 7,182.8→2,128.8, COM23 220.9→15,343.7. | Thirty settings/upload pairs match before/after. Signal advantage reverses after the swap; position alone is not causally isolated. No brand ranking or pooled BER ranking across changed received domains. |

Full denominators, cases, failed attempts and hashes are in the
[evidence index](../evidence/README.md). The initial native framed cohort has 47
selected frames in total; an independent check of each reconstructed block agrees
with the expected TDM boxcar of its received bits. That validates reconstruction
from corrupted bits, not equality with the original source waveform.

RX native words retain signed I10, native −Q10 and upper 12 metadata bits. Host
conversion to I8/−Q8 uses arithmetic shift 2, with no Q inversion, DC subtraction,
resampling, stitching or inserted erasure samples. Candidate selection is by
matching header/configuration count and then training fit, never payload BER or
PCM quality. Failed header acquisition leaves payload BER unmeasured.

## Temperature and stress context

The initial bare SDR cohorts explicitly disabled temperature queries. The later
closed fast/direct-PHY campaign retains **576 outside-window before/after S3
driver readings**, with successful install/enable/read/disable/uninstall status.
TX ranges reach **98.9 °C**, above its initial **10–80 °C** sensor request.
The pinned driver can auto-range and attempts eFuse correction; exceeding the
initial request alone does not invalidate that reading. Actual raw ADC, active
DAC/range and calibration status were not logged, and external accuracy remains
unverified. See the [SDK range note](../evidence/TEMPERATURE-RANGE-NOTE.md).
RX1 peaks at 65.1 °C and RX2 at 54.0 °C under the same externally unverified
accuracy scope. These separated finite bursts
and readouts are not a continuous thermal stress run, a calibrated thermal margin
or a causal explanation for decode errors. No in-loop SDR temperature or
throttling measurement is available. This method is distinct from the classic
ESP32's undocumented raw RTC indication.

The wider Diviner campaign ran two separate 365-second near-full CPU stress tests
on the classic CYD, with ~98.99%/~99.95–99.96% weighted core utilization. Their
raw thermal indications and timing remain in the
[original temperature record](https://github.com/techrote/cyd-diviner/blob/codex/perf-characterisation-001/evidence/TEMPERATURE.md).
Those tests are not S3 SDR stress tests or calibrated temperature measurements.

## Still not measured

Continuous source-to-DAC transport, synchronized one-way RF latency, an SDR DSP
RPC roundtrip, analog loopback/fidelity, channel isolation, controlled interference
response, calibrated RF power/spectrum/sample clock, sustained native capture,
video transport and a calibrated SDR thermal stress run remain NOT RUN. No
arithmetic frame duration, USB receive timestamp or store-loop rate substitutes
for these measurements.

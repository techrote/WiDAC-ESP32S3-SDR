# Physical measurements and their limits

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

The initial bare SDR cohorts explicitly disabled temperature queries; no in-loop
SDR temperature or thermal-throttling result is available. Probe source supports
outside-window sensor install/read/disable/uninstall with status reporting; driver
Celsius remains uncalibrated. It is distinct from the classic ESP32's undocumented
raw RTC indication.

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

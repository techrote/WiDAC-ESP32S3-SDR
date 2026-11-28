# Fan-assisted framed repeat

This is a separate closed cohort after the original
[`28aa418c` findings](MEASUREMENTS.md). Six one-second requested TX windows
produced twelve retained receiver snapshots. Source/images, uploaded symbol
hashes, full window settings and decoder core match the corresponding six
earlier windows; the source remains Diviner
`e8b4c8a9f5073db86706f9cebbaefb0476549ef6`. The separate
[fan evidence manifest](../provenance/fan-evidence-snapshot.json) records its
publication pin. Earlier results and their manifest remain unchanged.

| Requested baud / source | Receiver | Earlier matched cohort | Fan/moving-board repeat |
| --- | --- | --- | --- |
| 4.416 Mbaud / 48 kHz × 4, OSR16 | RX1 | Headers 3/3; 53/3,072 payload errors/bits | Headers 3/3; 56/2,560 (2.19%) |
| 4.416 Mbaud / 48 kHz × 4, OSR16 | RX2 | Headers 3/3; 41/2,816 | Headers 3/3; 64/2,816 (2.27%) |
| 8.832 Mbaud / 48 kHz × 4, OSR32 | RX1 | No headers; BER unknown | No headers; BER unknown |
| 8.832 Mbaud / 48 kHz × 4, OSR32 | RX2 | No headers; BER unknown | Headers 3/3; 196/768 (25.52%) |

The changed 8.832 Mbaud observation records header/payload recovery in this
particular complete context; it does not demonstrate a reliable higher-rate
audio link. Its three accepted known frames reconstruct only **six source
samples per channel**. Individual payload errors are 84/256, 16/256 and 96/256.
Different selected frame sequences/counts prevent a matched-sample comparison
of the 4.416 Mbaud error ratios. Earlier no-header observations remain unknown
BER, not a zero-error baseline or an RF packet-loss denominator.

All six source-CRC and checked-output contracts pass. Each requested one-second
window completes its target 4,416,000 or 8,832,000 source words with zero unsent
target tail. The earlier repetition with a 50-word tail remains in its original
cohort. Software endpoint timing and checkpoint CRCs are separate from per-word
RF jitter, physical delivery and latency.

The repeat retains **36 outside-window before/after driver readings**: TX
29.9–55.9 °C, RX1 39.1–44.1 °C and RX2 36.0–41.0 °C. New TX values lie within
the initial 10–80 °C sensor request; external accuracy remains unverified for
both cohorts. The pinned driver can auto-range and attempts eFuse correction,
so the earlier 98.9 °C indications are not invalid merely because they exceed
that initial request. Actual raw ADC, active DAC/range and calibration state were
not logged. The [SDK range note](../evidence/TEMPERATURE-RANGE-NOTE.md) records
the source evidence and distinguishes a possible repeated-install interaction
from a demonstrated diagnosis. The numerical difference is not an independently
calibrated cooling measurement. Airflow,
board/antenna motion, RF geometry, elapsed time, prior workload and
reset/calibration history co-vary. This experiment isolates none as the cause
of changed decoding or error ratios.

The separate pre-repeat idle check retains seven valid initial readings, its
failed status transaction and later read-only recovery. This partial observation
record stays separate from the 36-reading repeat ledger. The post-repeat
restoration receipt again verifies approved
audio profiles on COM22/COM23, idle; COM13 retains requested e8b TX, radio
reported idle. The CYD is unchanged by this S3 repeat.

See the [evidence index](../evidence/README.md) for exact reports, raw/derived
archive checksums, reflash/restoration receipts and the updated parent
temperature/coverage records. Native finite apertures, batch host decoding and
unsynchronized clocks remain. No live ADC/DAC, continuous on-device demodulation
or measured one-way audio latency was added.

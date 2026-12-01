# WiDAC Sink hard-underflow trace — HID Feature report 8

**Status: implemented and software/build qualified; physical device verification NOT-RUN.**

This diagnostic increment adds an optional HID Feature report without changing
the byte layouts of report IDs 1–7. It is intended to expose per-event context
for the receiver's hard frame-ring short reads observed in the R26 sequence
trials. It does not claim USB audio delivery, exact sample continuity, or
identify the upstream cause of a ring short read.

## Report contract

The HID report ID is 8. Its payload is exactly 56 bytes (57 bytes including
the HID report ID): an 8-byte header followed by two 24-byte records. It is
available on both firmware roles; a Source reports a valid empty trace, while
the Sink retains the two newest hard-underflow events in a fixed-size ring.

The header is little-endian where multi-byte fields are used:

| Payload offset | Size | Meaning |
| --- | ---: | --- |
| 0 | 1 | Version, currently 1 |
| 1 | 1 | Role: 1 Source, 2 Sink |
| 2 | 1 | Number of valid records, 0–2 |
| 3 | 1 | Reserved, zero |
| 4 | 2 | Total captured hard-underflow events, low 16 bits |
| 6 | 2 | Overwritten trace events, low 16 bits |

Each 24-byte record is ordered oldest to newest among the retained entries:

| Record offset | Size | Meaning |
| --- | ---: | --- |
| 0 | 4 | Firmware uptime in milliseconds, low 32 bits (wraps after about 49.7 days) |
| 4–8 | 5 | Saturating 12-bit missing, available and callback frame counts |
| 9–11 | 3 | Ring read and write positions, each modulo 4096 and packed to 12 bits |
| 12 | 2 | ASRC phase, low 16 bits of Q16 phase |
| 14 | 2 | Signed ASRC correction in ppm, saturated to int16 |
| 16 | 2 | Age of the last jitter-accepted UDP audio packet in microseconds, saturated at 65535 |
| 18 | 1 | Jitter queue depth |
| 19 | 1 | Last playout result: 0 not ready, 1 ordinary packet, 2 concealed packet |
| 20–22 | 3 | Expected UDP sequence, low 24 bits |
| 23 | 1 | Reserved, zero |

Counts and ring positions saturate or wrap only as specified above. Event totals
wrap at 16 bits in this report. The trace includes hard output-ring underflows;
startup ASRC prefill waits and session-reset silence are excluded. A packet age
of 65535 can mean either no recent packet or an age at/above the saturation
limit, so it is not an exact timestamp.

## Concurrency and callback cost

The UAC capture callback snapshots read/write positions and ASRC state while
holding the RX frame-ring critical section, then releases it before separately
sampling the jitter queue and expected sequence under the jitter lock. It never
nests those locks. The snapshot is therefore intentionally near-event context,
not an atomic view of ring and jitter state at one instant.

The callback only uses fixed-size stack/local records, atomic reads, and short
critical sections. It does not log, allocate, wait on a task/event, or perform
USB control I/O. The HID GET_REPORT path copies the two bounded records while
holding the trace lock. The report is sampled over EP0; it cannot prove that an
audio packet reached the host.

## Validation and limitations

Report IDs 1–7 retain their descriptor definitions and payload sizes. Descriptor
source validation expects ID 8 as a 56-byte Feature payload. Host parser
self-checks exercise packed frame counts, ring positions, timestamps, ASRC,
age since the last packet accepted into the jitter queue, jitter depth, expected
sequence, malformed count/version, and short reports. A standalone C codec test
covers empty reports, all fields, low-bit packing, saturation, bounded record
count and millisecond uptime conversion across the 32-bit microsecond boundary
under ASan/UBSan. Offline tests
and the pinned ESP-IDF RX build are run with this change.

Fresh local RX and channel-13 TX builds used ESP-IDF 5.5.6 at revision
`880a203ae603d08a94d06aa01e0d6761958e5e9e`, target ESP32-S3, network tag
`R18-CH13`, country `GB`, and the default microphone-prefill setting enabled.
The RX app is 805,072 bytes, SHA-256
`bdcdc11d9cd6164f4fcd48bb1ffa589d1bad842a9ef15db13568358064f882d6`; the TX
app is 800,160 bytes, SHA-256
`ecf430e55422a3c1a0f8e25acd3772ec02251d6ebd9e360c6ac5973bf452d4c5`. Both
receipts report the same source-tree SHA-256
`f6d9bc6c4b9c80bcfaa661fd72b8452f01dc143d190443c1a279e1b28269f973` and
sdkconfig SHA-256
`69988f69d08050b4ed018fb5dfcebcea3f412536f35064ebdd132504ad3e0759`. The
compiled HID descriptor was byte-checked against source for both roles (79
bytes; SHA-256
`6552898b2396a5cad9a6af218c7a7bb9c64d19bd34c7bbc8ec60a605c003531e`). These
builds came from a dirty working tree and remain local diagnostic artifacts,
not published or physically qualified firmware packages. The Source's empty
report 8 has not been read from physical hardware.

No physical firmware with report 8 has been installed or exercised. The next
physical gate is to capture a pre-event and post-event Feature report during a
repeatable Sink short-read, verify monotonically increasing event/overwrite
counters and plausible per-event ring/ASRC/jitter fields, and compare the
report timing against host/HID/UDP receipts. Until then this feature is
software/build qualified only.

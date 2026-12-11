# Adaptive transport candidate — experimental / Draft / HOLD

This implementation is a separate opt-in path. It leaves the original packet wire version, legacy jitter functions, existing HID report layouts and USB PCM16 stereo 48 kHz format unchanged.

## What is implemented

The production C core wraps the existing bounded 16-slot packet storage. Its controller adds a 32-observation relative-transit window, p95-minus-minimum delay estimation, configurable fixed or adaptive reserves, bounded zero/one/two-packet service, explicitly distinct startup/priming/active/disturbed/recovering states, a four-retired-session guard and exact ownership counters. It allocates no streaming memory.

The delay estimator compares sender timestamp differences with receiver arrival differences. The clocks need no absolute synchronization. Accepted reordered packets contribute to the delay distribution without moving its forward clock anchor backward. The 32-sample window limits slow clock-drift contamination; it is not a hardware clock estimator. More than two seconds between clock observations, a backward forward-stream timestamp, or a timestamp reset invalidates the delay window.

Default reserve profiles are 5, 10, 20 and 40 ms (1, 2, 4 and 8 packet equivalents). Adaptive profiles can rise to 40 ms, increase immediately on measured demand or disturbance, and decrease one packet after a five-second quiet interval. These are requested queue reserves, not asserted physical latency.

## Controller separation

The ASRC pre-read target is fixed by the firmware profile. This controller never changes it or changes sample rate. The pinned microphone callback consumes 480 frames every nominal 10 ms. A healthy service opportunity normally transfers one 240-frame packet. Urgent service uses the post-read safety floor, max(480, ring target minus 480), not the pre-read target. High packet occupancy can request two transfers only with actual ring room.

At initial priming, the required queue population includes both desired queue reserve and current PCM-ring deficit, up to 16 packets. Otherwise a nominal queue cushion would disappear immediately into the empty PCM ring. During active streaming, raising a reserve is opportunistic: packets are never withheld solely to achieve it while the ring's safety floor is threatened. This avoids claiming an instantaneous latency increase that cannot physically be produced without changing playback or stopping.

The healthy() predicate is false while priming, disturbed or recovering, including a 200 ms settling period after either upward or downward target changes. Firmware can freeze its occupancy PI integral during these transitions while independently timed source-frontier estimation continues. Transport and ring snapshots must be taken under separate locks; never nest them.

## Ownership and fault semantics

Every accepted packet is either still queued, delivered as original PCM, or explicitly discarded at a session change, resynchronization or endpoint reset. The C fixtures assert this partition.

A gap is inferred only when a later accepted sequence/frame coordinate proves it. If no future packet exists, an empty queue is an unknown interruption; it does not fabricate a missing-packet count. Short gap repair waits for reordering unless the ring is low. A generated zero packet has info.concealed=true and a dedicated counter. Later DSP concealment must preserve that attribution.

Far-ahead resynchronization distinguishes previously received but unplayed packets from absent packets. It does not count received discards as network loss. No output is generated for skipped resynchronization gaps, so those counts are separate from generated concealment. Strict matching of source frame and sequence coordinates catches unexplained discontinuities. Naturally wrapped 32-bit sequences and 64-bit frame/timestamp counters are covered.

A delayed packet from one of four retired source sessions is rejected without changing the active epoch. This bounded guard is not global session authentication. Firmware must publish a ring-generation change only when an accepted packet actually changes the jitter session; merely seeing a different incoming ID is insufficient.

## Comparative laboratory

Run from repository root:

```sh
python experiments/widac/audio-udp/renaissance-lab/run_transport.py --seconds 120 --output transport.json
python experiments/widac/audio-udp/renaissance-lab/run_transport.py --seconds 120 --long-seconds 7200 --output transport-long.json
python experiments/widac/audio-udp/renaissance-lab/run_transport.py --seconds 40 --sanitize --output transport-san.json
```

C11 GCC or Clang is required; MinGW-w64 GCC is supported on Windows. There are fourteen implemented modes: legacy, predecessor clock-v2, four fixed reserve policies, adaptive 5–40/10–40 ms policies, and six opt-in guarded variants of the new policies. New transport modes retain the predecessor's actual Q32 ASRC to isolate transport changes; integrated DSP/USB candidates need their own cumulative comparison.

Each mode receives identical packet-indexed populations: nominal timing; TX+200/RX−200 ppm; opposite skew; independent sinusoidal drift; variable network delay; loss/duplication/reordering; delayed source production; delayed playout service; sender/receiver restarts and retired-session packets; and an 80 ms correlated network stall. The long option adds eighteen separate two-hour cases. The source-stall population intentionally reduces average generation rate beyond the ASRC ±2,000 ppm range; it is retained as an adverse capacity case, not a no-loss acceptance requirement.

The predeclared gates require bounded ownership and memory, boundary fixtures, and zero post-priming hard zeros/ring drops for new modes in nominal and constant ±200 ppm cases. Intentional fault results remain visible regardless of quality. A green gate does not mean every scenario is continuous.

Outputs include exact source/binary hashes, full per-case JSON, queue/ring/requested-reserve distributions, 100 ms occupancy CSVs, packet residence and generation-to-ASRC age, recovery intervals and distinct zero/conceal/discard counters. Histogram p50/p99 values are lower bounds in one-millisecond bins; maxima are measured at microsecond resolution. The final histogram bucket includes values at or above 511 ms.

This pipeline starts host-style consumption after a 250 ms warmup. It does not model TinyUSB FIFOs or Windows buffering and does not evaluate the original strict startup window. No numerical age from it is an end-to-end hardware latency measurement. The historical R27/R28 full-window policy remains unchanged.

## Optional duplex scheduler

widac_duplex_schedule.{h,c} is a reusable experimental task-context scheduler for two independent bounded packet owners. It allocates each direction a turn before catch-up service, limits the aggregate to two or four attempts per 5 ms window, limits each lane to one or two attempts, and generation-fences plans and completion receipts. Stale plans and duplicate completion reports are rejected.

The one-hour virtual scheduler fixture verifies two continuously active 200-packet/s lanes, work budgets, ownership conservation, time wrap and generation changes. This does not implement or qualify both UAC directions on the boards, Wi-Fi contention, actual socket blocking, RF airtime or full-duplex continuity. It is disabled unless an explicit integration uses it. No protocol extension or FEC is enabled.

## Custody and qualification

The initial local controller/fixture completed 6,566,711 checks before the shared workspace went offline. Source was reconstructed through the authorized specialist branch, including subsequent corrections, and hosted qualification is authoritative for exact published commits. Do not transfer the earlier local result to a different source identity.

The first cumulative head 5baaba32e250988ee5e456791542578b120bcbe9 passed Linux and Windows 80×120 s transport populations plus Linux 80×40 s ASan/UBSan, with all four scoped gates true. That head used the earlier urgency policy. The corrected post-read policy was subsequently tested at e8453b12df8483d88244191d0cc8848be39a28b0. Linux, Windows and the two-hour transport cases passed the scoped gates, but the disturbance results below disqualify interpreting that green gate as adaptive resilience. Numerical details and exact final selection belong to the cumulative mission report.

## Retained negative: nominal reserve did not persist

The exact e8453b12 transport [Linux job 149662460200](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48689946597/job/149662460200) retained these 120-second outcomes. All modes received the same packet-indexed inputs; no network packet was deliberately lost in the jitter scenario.

| Mode | Jitter generated gaps | Late/rejected packets | Packet-to-ASRC median/p99 lower bounds |
|---|---:|---:|---:|
| clock-v2 | 0 | 0 | 60 / 65 ms |
| fixed 5 ms | 825 | 825 | 45 / 50 ms |
| fixed 10 ms | 886 | 886 | 45 / 55 ms |
| fixed 20 ms | 874 | 874 | 45 / 65 ms |
| fixed 40 ms | 797 | 797 | 45 / 85 ms |
| adaptive 10–40 ms | 874 | 874 | 45 / 65 ms |

Every new mode had zero ring hard-zero frames in this jitter case because generated gap packets occupied the ring. That is an audio-data continuity failure despite favorable underflow accounting. The loss/duplicate/reorder population generated 1,374 gap packets for adaptive 10–40 ms with only 114 injected losses, compared with 114 gaps for clock-v2. In the two-hour low-jitter populations, adaptive 5–40 ms also repeatedly changed its reserve (over 1,000 increases and decreases); adaptive 10–40 ms did not. These observations remain adverse findings.

Source review identifies a plausible mechanism: the original hold rule required ring occupancy at least one packet above the ASRC pre-read target. The ASRC then removes excess ring phase and the packet reserve drains. Merely increasing the requested queue reserve does not maintain its latency; all fixed policies settled to a nominal median age around 35 ms in this population.

The independently selectable `reserve_guard` flag changes only the hold decision: when the queue is at or below its requested reserve, service pauses unless the ring is below its post-read safety floor. The bounded emergency refill and fixed ASRC ring target remain unchanged. Existing defaults leave this flag false. Six guarded laboratory modes replay the exact same populations, so this mechanism can be tested rather than presumed fixed. It may trade additional realized queue latency for fewer late rejections; it must not be promoted from a profile label alone.

Earlier 005/006 sanitizer runners captured process stderr and did not make UBSan recovery fatal. Their assertions and fatal failures remain useful evidence, but a successful exit alone cannot exclude recoverable UBSan diagnostics. The current runners add `-fno-sanitize-recover=all`; strict sanitizer qualification requires a new run with that exact configuration. This is a discovered gate limitation, not evidence that an actual undefined operation occurred.

## Completed coupled comparison

See [checkpoint 007 selection](transport-selection-007.md) and its [machine-readable receipt](transport-selection-007.json) for the completed matched short, fatal-sanitizer and two-hour coupled results. The actual configurations retain distinct latency, packet-gap, ring-starvation, USB-transfer and controller-activity trade-offs. No physical acceptance follows from these host experiments.

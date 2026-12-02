# WiDAC audio clock and transport renaissance — Draft/HOLD

## Scope and custody

Pinned donor: `1cb5c3962f6dcf3f1f817ab7b3b82b2b290d748d`, [PR #3](https://github.com/techrote/WiDAC-ESP32S3-SDR/pull/3).
This is a separate offline candidate. It must not replace the active R27/R28 physical investigation, change radio settings, flash either board, or be merged without physical acceptance. TX, UAC descriptors, wire version, USB prefill policy, existing HID payloads and default RX algorithm are unchanged. No new physical reliability claim is made.

## Executable laboratory

Requires Python 3 and a C11 GCC or Clang compiler (MinGW-w64 GCC on Windows). Run from repository root:

```sh
python experiments/widac/audio-udp/clock-lab/run.py --output clock-receipt.json
python experiments/widac/audio-udp/clock-lab/run.py --ring-seconds 3600 --pipeline-seconds 1800 --output clock-long.json
# Linux sanitizer pass
python experiments/widac/audio-udp/clock-lab/run.py --ring-seconds 12 --pipeline-seconds 30 --sanitize --output clock-san.json
```

The runner compiles three executables from the actual shared C core with assertions enabled. It records compiler, flags, source and binary SHA-256, seeds, duration, full per-case metrics and six explicit gates. It returns nonzero for gate failures; the baseline and rejected experimental configurations remain in the results. All virtual clocks and buffers are bounded. No sockets, hardware, or device discovery are performed.

- clock_lab.c: independent PCM producer/consumer with +/-200 ppm, +/-900 ppm, bounded delayed production, slow sinusoidal drift and repeated consumer resets. Seed 123456789. Stress 0 steady, 1 delayed producer, 2 drift, 3 synthetic reset every 15 s. First-sample-per-callback independent linear interpolation reference.
- pipeline_lab.c: actual TX ring/ASRC, actual jitter window, actual RX ring/ASRC, virtual source host, source service, TX packet clock, RX packet service, RX microphone task, host-capture clock and bounded 2–6 ms delivery delay. Seed 0x594d4143. Modes 0 legacy, 1 guarded Q32 only, 2 guarded Q32 + adaptive service and epoch reset. Clock skew sets TX +skew and RX -skew; host clock offsets are half that magnitude. Lifecycle scenario uses persistent source, 10 s capture/5 s idle, one intentional 30 ms packet interruption and one source session-ID transition. It does NOT emulate exact TinyUSB FIFO/flow-control or FreeRTOS concurrency; the USB FIFOs and service timing are abstract. Host FIFO short/drop is deliberately separate. It starts capture after 250 ms warmup; first app nonzero is measured relative to capture activation, NOT a host or end-to-end latency claim.
- clock_core_test.c: 115,200 all-sample checks against independently computed double-precision linear interpolation, extreme PCM, multitone, impulse, deterministic ramp, music-like fixture, phase and uint32 ring-index wrap. Exhaustive 17 x 4097 queue/ring budget boundaries and once-per-generation discard test. This is not a concurrent FreeRTOS test.
- interpolation_study.py: separate floating-point ideal-sine comparison of linear versus four-point Catmull-Rom, and a 1 ms fade thought experiment. Neither cubic nor fade is deployed. Cubic overshoots full scale by up to 25% on enumerated corner fixtures and needs extra history/lookahead. A fade generates 48 frames and reconstructs none; retain underlying error counters.

## Recorded results and decision

See [local machine-readable summary](../../../../evidence/widac-audio-udp/clock-transport-renaissance-001/local-summary.json). Local Linux GCC 14.2.0 ran 15 x 3600 s ring cases and 9 x 1800 s pipeline cases, plus a sanitizer boundary pass. All six scoped gates passed; this is NOT a strict full-window continuity pass. Local code identity is established by exact SHA-256 and Git blob matches, not a complete local repository checkout. CI generates full receipts against its checkout and exercises both Linux and Windows. Firmware build status is independently qualified in CI; no local ESP-IDF toolchain was used.

| One-hour +900 ppm delayed-production case | Legacy | Q32 at 960 | Q32 at 1200 |
|---|---:|---:|---:|
| Mean occupancy, frames | 1158.532 | 959.994 | 1200.014 |
| Mean requested correction change, ppm/callback | 55.471 | 2.048 | 2.055 |
| Hard zero frames | 0 | 562 | 0 |
| Dropped frames | 0 | 0 | 0 |

The legacy integral advances per callback and saturates at roughly 312 ppm integral contribution. Q16 step quantization is ~15.26 ppm. The experimental time-normalized PI uses a 250 ms occupancy smoother, 3 ppm/frame proportional gain, 3 ppm/frame/s integral gain, bounded +/-1500 ppm integral, +/-2000 ppm output and Q32 phase. Report 8 keeps the upper 16 phase bits. The unguarded 960-frame candidate is rejected: it eliminates incidental reserve and regresses under a delayed producer. 1200 frames means 25 ms nominal pre-read target (+5 ms relative to baseline), NOT a measured end-to-end latency increase. It does not remove startup silence or prove host audio delivery.

| 1800 s TX +200/RX -200 ppm, zero injected network loss | Legacy | Q32 + reserve | Q32 + packet service |
|---|---:|---:|---:|
| Jitter rejects | 2302 | 2302 | 0 |
| Concealed packets | 2159 | 2159 | 0 |
| RX hard zero frames | 11033 | 7933 | 0 |
| Peak queued packets | 16 | 16 | 8 |

Packet service uses 0/1/2 pops per 5 ms opportunity: when primed, queue >=8 and room for 480 frames, budget two; queue <=4 and ring >=target+240, budget zero; otherwise one. This separates intermediate packet-clock imbalance from PCM drift. With the opposite skew all three variants avoid hard RX faults in these scenarios. With the intentional interruption/session-change and 120 starts, mode 2 still records six concealed packets (six deliberately lost), 1920 unprimed zero frames, 480 explicit reset-zero frames and five silent app blocks. Do not infer uninterrupted audio from the scoped gate. The abstract host FIFO still reports 8053 short frames or 8581 dropped frames in the opposite steady-skew cases; no USB continuity qualification follows.

Linear interpolation remains selected: normalized RMSE vs ideal sine at 997 Hz is 0.00151 (cubic 0.0000295), at 16 kHz 0.352 (cubic 0.220). All-sample implementation-oracle max difference 1.709 LSB is agreement with the *linear interpolation* reference, not ideal bandlimited reconstruction or end-to-end fidelity. Timestamp-informed estimation and adaptive target tuning remain future controlled comparisons.

## Firmware candidate and lifecycle

Build the existing RX role with `-RxClockV2` on the pinned build.ps1 or `-D WIDAC_RX_CLOCK_V2=ON` in the existing ESP-IDF workflow. The default is OFF. TX is rejected if the flag is set. The build receipt reads the actual main.c compiler command and cache; it records the profile and optional diagnostic flag. CI builds both legacy and clock-v2 RX profiles with the existing pinned SDK, component lock, endpoint semantics and existing paired network build parameters. The candidate leaves CONFIG_UAC_MIC_PREFILL_ON_START enabled unless a separate profile is deliberately chosen.

Existing idle reserve remains target+960 frames (2160 experimental). Existing stream-start trim is retained, at the selected target. Source session changes publish generation under jitter lock; ring producer and consumer call a once-per-generation discard under ring lock so the second observer cannot erase already admitted new-epoch PCM. Popped old-generation packets detected before ring admission are counted as ring drops. Locks are not nested; a callback already in flight during a generation change can still cross the transition. Explicit session-reset silence remains; neither it nor unprimed waiting is hidden. Wi-Fi reconnect/suspend behavior is not newly qualified. Host-service timings, old-session datagrams arriving after a new session, heavy jitter, FreeRTOS preemption, lock hold time, and actual ESP32 cost require additional testing.

The clock candidate adds three compact atomic counters (hold budgets, extra budgets, stale frames). Optional `-RxClockLog` or `-D WIDAC_RX_CLOCK_LOG=ON` logs at most one status line per ~10 s. Off for timing acceptance; measure overhead separately. Existing Report 8 diagnostics remain unchanged. Counts of budgets are not counts of actual pops. No new control app is necessary.

## Physical handoff for Luna (NOT RUN)

1. Finish the original R27 corrected-pair no-prefill A/B and R28 trace investigation without this candidate. Retain the physical R26 failed strict receipt, 15/20 startup passes, 19/20 silent first slices and 347 generated zeros. The corrected R27 image is not yet physically qualified in the pinned evidence.
2. Only after owner authorizes a separate matched-pair candidate, use exact build receipts and image hashes. Compare legacy vs clock-v2 while holding source firmware, UAC FIFO prefill setting, network settings, USB format and host capture procedure constant. Keep the no-prefill comparison separate; do not change both factors at once.
3. Run the unchanged 20 x 10 s persistent-source startup policy, full-window 997 Hz tone and five-minute trials, then longer 30 min/under-load runs. Report first host nonzero time, all startup silence, source underflow, jitter reject/conceal, ring short-read, host-position and FIFO errors independently. Retain Report 8 when an event occurs; a readable empty report is not an event capture.
4. Exercise reconnect/suspend, stop/start, source session transitions, controlled local transport interruption, and recovery. Compare actual phase/frequency alignment and continuity against appropriate resampling-aware oracles; never equate bit mismatch with packet loss. Measure callback/lock time, playout cadence, and CPU cost with diagnostics off; separate diagnostic-on overhead checks.
5. Keep Draft/HOLD until owner reviews measured latency and strict full-window results. No flash, radio change, or hardware test has been performed by this mission.

## Remaining limitations

No raw R26 timing/PCM trace replay: the pinned repository contains receipts and archive identities, not the complete raw capture in the host workspace. No hardware/USB emulation; no claim of exact FreeRTOS scheduling or host SOF feedback. No production higher-order interpolation or concealment. Tests do not prove concurrent firmware lifecycle correctness, universal jitter tolerance, or control stability outside the explicit matrix. Physical clock mismatch has not been measured.

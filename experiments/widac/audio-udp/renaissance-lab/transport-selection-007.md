# Transport and coupled pipeline selection — checkpoint 007

**Experimental / Draft / HOLD.** These results execute the production C DSP, packet and microphone-policy cores against deterministic clocks and abstract USB FIFOs. They do not execute ESP32 boards, RF, TinyUSB interrupts or Windows audio.

Source: `275015d8e08028922994f9974fdc193266d95982`, tree `b3c34c92d587caae7e209dad84301151266b5842`. The [complete compact receipt](transport-selection-007.json) preserves configurations, all selected scenarios, control isolation, target sweeps, recovery phases and artifact hashes.

## Matched short populations

[Linux](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48701191799/job/149700942783) and [Windows](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48701191799/job/149700943068) passed 502 coupled cases of 60 seconds each. Every logged result matches across operating systems. All 264 previously logged coupled cases and 140 standalone transport cases reproduce checkpoint 005. Linux also passed 437 coupled cases of 30 seconds and 140 transport cases of 40 seconds with fatal ASan/UBSan settings, correcting the earlier recoverable-UBSan gate limitation.

The table uses identical inputs for every candidate. Ages are modeled source-USB-to-host ages of the leading supported input, tagged at packet granularity. Median and p99 are the lower bounds of 1 ms histogram bins. They exclude real application and WASAPI buffering and must not be described as physical end-to-end latency.

| Firmware configuration | Ring target / guarded queue minimum | Nominal age median / p99 | Generated gaps, 13 ms jitter | Ring hard-zero frames, 30 ms stall | Ring hard-zero frames, injected-loss case | Empty USB transfers, partial acceptance |
|---|---|---:|---:|---:|---:|---:|
| Original reference | 960 / original policy | 72 / 75 ms | 0 | 0 | 409 | 258 |
| Predecessor clock-v2 | 1200 / predecessor policy | 77 / 80 ms | 0 | 0 | 1,414 | 258 |
| balanced-centered | 1200 / 10 ms | 64 / 71 ms | 16 | 412 | 0 | 0 |
| resilient-centered | 1440 / 20 ms | 79 / 86 ms | 0 | 0 | 0 | 0 |
| balanced-v2 | 1200 / 10 ms | 64 / 71 ms | 9 | 477 | 0 | 0 |
| resilient-v2 | 1440 / 20 ms | 79 / 86 ms | 0 | 0 | 0 | 0 |

All six modes generate 105 gap packets for 105 injected losses in the loss population. The four centered candidates each generate one gap packet during the nominally loss-free 30 ms stall. Thus the resilient rows are not lossless merely because their ring hard-zero count is zero. Packet gaps and ASRC output hard zeros are distinct quantities and must not be merged into an unsupported sample-delivery total.

The v2 firmware candidates disable the rate observer entirely. Separate stable-observer-plus-v2 rows isolate controller dynamics from feedforward removal. Restoring predecessor dynamics is not uniformly better: it reduces balanced jitter gaps, slightly worsens the balanced stall underflow, and introduces 179 near-limit callbacks in the nominal short case versus zero for the current dynamics.

## Buffer placement and bounded recovery

The target sweep isolates queue reserve from PCM-ring capacity. At a fixed 1,200-frame ring target, a guarded 20 ms queue minimum yields no ring hard zeros in the tested nominal, drifting-clock, jitter, stall or loss cases. Its nominal age is 74 / 81 ms. A 10 ms queue with a larger 1,440-frame ring still has 16 jitter gaps and 172 stall hard-zero frames. The 1,200 / 20 ms combination is a modeled parameter result, not an exact selected target-image configuration in this checkpoint; it is retained for a matched subsequent evaluation.

The optional production recovery helper grants capacity-based refill for 250 ms after producer demand remains unfulfilled for 3 ms. The ten predeclared clustered-task-stall phases retain these totals:

| Policy on the guarded balanced pipeline | Empty USB transfers | Ring hard-zero frames | Maximum modeled source-to-host age |
|---|---:|---:|---:|
| Centered demand | 1,385 | 0 | 134 ms |
| Centered demand plus recovery window | 1,025 | 0 | 103 ms |
| Continuous capacity demand | 925 | 0 | 109 ms |

The recovery window reduces empty transfers by 26.0% in this population and has zero nominal activations. Phases 0 and 2 show no reduction, and an isolated 25 ms producer stall still causes 56 empty transfers. Its maximum final-FIFO age rises from 6.9 to 12.9 ms; reduced upstream backlog lowers the whole modeled age in the clustered population. Continuous capacity demand remains a negative steady-state alternative because the pinned USB flow controller can bias sample demand by about +1,894 ppm.

This recovery comparison applies to the current-dynamics, stable-observer guarded centered pipelines with the independent hybrid option enabled. It does not qualify a v2/no-observer/hybrid combination or the complete standalone usb-demand-hybrid profile. Keep it opt-in.

## Two-hour clocks

The [completed long job](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48701191799/job/149700943246) passed 41 separate two-hour coupled cases, plus 437 repeated short cases: 89.2833 aggregate virtual hours. Its standalone transport campaign adds 18 two-hour cases plus 140 short cases: 40.6667 aggregate virtual hours. These totals describe repeated virtual experiments, not physical running time.

Every exact centered candidate has zero generated gaps, ring/source hard zeros, empty USB transfers and underfilled suffixes in all three quiet-clock populations. The order below is opposing four-clock relationships in both directions, then independent sinusoidal drift.

| Firmware configuration | Median ages across three cases | p99 ages across three cases | Near-limit callbacks across three cases |
|---|---|---|---|
| Predecessor clock-v2 | 80 / 57 / 67 ms | 83 / 60 / 82 ms | 0 / 0 / 0 |
| balanced-centered | 63 / 63 / 63 ms | 68 / 68 / 69 ms | 0 / 0 / 0 |
| resilient-centered | 78 / 78 / 78 ms | 83 / 83 / 84 ms | 0 / 152 / 0 |
| balanced-v2 | 63 / 63 / 63 ms | 71 / 68 / 68 ms | 55 / 230 / 179 |
| resilient-v2 | 78 / 78 / 78 ms | 86 / 83 / 83 ms | 0 / 143 / 179 |

The near-limit count is the existing field named correction_saturated_callbacks: it counts absolute correction at least 1,990 ppm against a 2,000 ppm bound, including values just below the exact clamp. The observer-disabled profiles apply no feedforward callbacks. All 28 previous long coupled rows reproduce checkpoint 006 exactly. Capacity-demand alternatives still generate 64,869–65,618 ring hard-zero frames in the opposing-clock case, and the gentle-controller alternatives still fail the varying-clock population. Standalone adaptive 5–40 ms also retains more than 1,000 reserve increases/decreases over two hours; the selected 10–40 ms alternative does not. These adverse findings remain in the receipt.

The long cases do not replace the short disturbance campaign: they are independent-clock runs without the repeated loss/stall injections. Greater correction activity in v2 variants is measured; its audible effect and target CPU cost are not.

Standalone recovery-interval endpoints differ between reference and adaptive modes. References end at the next non-underflow callback; new modes also require healthy state, including eight valid packets and 200 ms after the last disturbance. Those state intervals do not establish a normalized cross-profile settling or audible-recovery advantage.

## Physical selection remains open

The shorter-latency balanced variants retain jitter and interruption failures. The resilient variants trade about 15 ms of modeled nominal age for stronger continuity in the selected disturbances. The reference profiles remain necessary controls: they outperform the new balanced variants in the no-loss jitter/stall populations while retaining other clock, partial-transfer and loss-recovery limitations.

Initial microphone FIFO prefill remains 539 frames, and every modeled first 10 ms slice remains silent. No R27/R28 startup gate is waived or passed by these results. Already-enqueued old-epoch FIFO audio remains separately counted. An empty or underfilled USB transfer in this model is not a measured WASAPI discontinuity.

There is no forced universal winner. Use the finite matched campaign in CODEX-HANDOVER.md to compare exact specimens, full startup windows, actual latency, target cost and audible continuity. The algorithms stay frozen; physical acceptance remains HOLD.

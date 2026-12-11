# Final transport configuration follow-through — checkpoint 009

**Experimental / Draft / HOLD.** The named firmware configuration `resilient-1200-centered` now has matched short faults, three two-hour clock cases, fatal sanitizer execution, Linux/Windows reproduction and an actual pinned ESP32-S3 build. No C implementation file changed between checkpoints 007 and 009.

Compiled source is `436e605ad0d107809cf047ad8a152b01bd86069f`, tree `c8934f326279789f8d9eb829ad5cd0e5b53d8e08`. See the [exact receipt](transport-selection-009.json), [completed checkpoint 007 comparison](transport-selection-007.md), and [checkpoint 009 workflow](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48704598018).

## What the configuration changes

It retains the current adaptive controller, cubic kernel 1, original STABLE observer, normal phase policy, guarded adaptive packet reserve of 20–40 ms, centered USB demand, generation fencing and original 539-frame FIFO prefill. Packet and ring concealment remain off. Only the fixed PCM-ring target changes from 1,440 to 1,200 frames.

| Measurement | resilient-centered, 1440 frames | resilient-1200-centered |
|---|---:|---:|
| Nominal modeled age, median / p99 | 79 / 86 ms | 74 / 81 ms |
| Long-clock medians, three cases | 78 / 78 / 78 ms | 73 / 73 / 73 ms |
| Long-clock p99 ages, three cases | 83 / 83 / 84 ms | 78 / 78 / 79 ms |
| Ring hard zeros, 13 ms jitter | 0 | 0 |
| Generated packet gaps, 13 ms jitter | 0 | 0 |
| Ring hard zeros, 30 ms network stall | 0 | 0 |
| Generated packet gaps, 30 ms stall | 1 | 1 |
| Ring hard zeros, injected-loss case | 0 | 0 |
| Generated gaps, injected-loss case | 105 | 105 |
| Empty USB transfers, isolated 25 ms task stall | 56 | 56 |

All three new two-hour cases also have zero source hard zeros, empty USB transfers and underfilled transfer suffixes. Their maximum modeled source-to-host ages are 79.403 / 81.956 / 81 ms. The opposite-clock case retains 152 near-limit controller callbacks; the existing field counts absolute correction at least 1,990 ppm against a 2,000 ppm bound.

These are ages of tagged leading supported input through production C cores and abstract FIFOs. The 1 ms histogram quantiles exclude real application and WASAPI buffering. They are not physical end-to-end latency. The 5 ms improvement is a measured result for the declared populations; it does not prove equal margin against every later interruption.

## What still fails or remains unmeasured

The network-stall case still generates one missing packet. Injected losses remain missing source data despite zero ring starvation. The 25 ms producer outage retains 56 empty transfers; the phase-zero clustered outage retains 118. The out-of-range clock case retains 246 source-ASRC hard-zero frames.

All modeled first 10 ms capture slices remain silent with the preserved default prefill. The lifecycle case retains 641 previously enqueued old-epoch FIFO frames. No R27/R28 startup requirement is weakened or passed, and pending-block fencing is not a consumer-safe FIFO flush.

The complete short population contains 516 cases per OS: the preceding 502 cases plus all 14 scenarios for this configuration. Every old row reproduces checkpoint 007 and every short row matches across Linux and Windows. Linux additionally passes 451 thirty-second coupled cases with fatal ASan/UBSan. The long campaign contains 44 two-hour coupled cases plus 451 repeated short cases, totaling 95.5167 aggregate virtual hours. All 41 previous long rows reproduce checkpoint 007. Standalone transport results remain separately recorded at 40.6667 long-campaign virtual hours.

## Exact target images and hybrid mapping

[resilient-1200-centered target job](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48704598018/job/149714600077) built the 823,728-byte application:

`edb2a687115c9a11c60d0808527c3df28dc8f660b4fb7a9ac3b6469936eb9e6a`

The [matching hybrid target job](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48704598018/job/149714600085) built a separately labelled balanced-hybrid-centered-rx image. Its resolved profile remains `balanced-centered`, with `usb_hybrid=1`; it is enabled by `-DWIDAC_RX_USB_HYBRID=ON` or `-RxUsbHybrid`. Its 824,128-byte application hash is:

`89f2a56fb851f592d877023d5234793fdf05e570ca3cd37d0099f1ddde867f4d`

That image matches the current-controller, STABLE-observer guarded balanced pipeline used for the ten-phase recovery experiment. It does not qualify a v2/no-observer/hybrid combination or the complete standalone usb-demand-hybrid profile. The initial isolated outage, phases 0 and 2 with no improvement, and the continuous-capacity comparator remain retained negatives.

App, ELF, sdkconfig, profile-manifest and archive hashes are preserved in the JSON receipt. These are compiled images, not flashed or physically accepted specimens.

Standalone transport recovery intervals are not a normalized cross-profile settling measure: references end at the next non-underflow callback, while new modes additionally require the healthy state (eight valid packets and 200 ms after the last disturbance). The retained traces support a common offline definition; no audible recovery-speed advantage is claimed from those unlike endpoints.

## Candidate decision

Include resilient-1200-centered as a lower-latency resilient candidate in the finite physical campaign, alongside the existing resilient and reference profiles. Keep the balanced candidates for the smaller-delay trade-off and the v2/no-observer variants as independent control alternatives. Keep hybrid and waveform recovery opt-in. The result supports an additional measured choice; it does not force a universal winner.

The original startup gates, real target cost, peak SRAM, actual Wi-Fi contention, calibrated end-to-end timing, audibility and full-duplex acceptance remain physical work under CODEX-HANDOVER.md.

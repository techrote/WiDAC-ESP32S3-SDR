# WiDAC — Adaptive Wireless Audio Renaissance 002

**Experimental / Draft / HOLD.** This mission delivers implemented firmware, independently selectable controls, target images, executable Windows evaluation tools and reproducible numerical evidence. It does not establish physical end-to-end continuity, startup acceptance or full-duplex acceptance.

The primary new receiver candidate for physical comparison is **resilient-1200-centered**. It retains the guarded 20–40 ms packet reserve while reducing the ring target from 1,440 to 1,200 frames, saving 5 ms in the matched nominal model without adding failures in the selected short or two-hour clock cases. The comparison also retains **clock-v2, balanced-centered and the 1,440-frame resilient-centered control**. The new v2-dynamics integrated variants remain useful alternatives; their mixed results do not justify replacing every centered candidate. Cubic is the economical first kernel to evaluate, with FIR16 as a separate high-frequency alternative. Packet concealment and hybrid USB recovery remain opt-in.

## Delivery and exact identities

The implementation is in [Draft PR #5](https://github.com/techrote/WiDAC-ESP32S3-SDR/pull/5), based on the authenticated predecessor. The physical Luna branch was not modified.

| Identity | Value |
|---|---|
| Predecessor commit | b25f119bd4fc1626cc2ff668a081d4f9e6422ccf |
| Predecessor tree | 612647c0013ed0623b7f7de133bf0ad748f9b90c |
| Physical R28 commit | 1cb5c3962f6dcf3f1f817ab7b3b82b2b290d748d |
| Compiled delivery commit | 436e605ad0d107809cf047ad8a152b01bd86069f |
| Compiled delivery tree | c8934f326279789f8d9eb829ad5cd0e5b53d8e08 |
| Pinned ESP-IDF 5.5.6 commit | 880a203ae603d08a94d06aa01e0d6761958e5e9e |
| Qualification | [Checkpoint 009 run](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48704598018) |
| Prior matched numerical receipt | [Checkpoint 007 run](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48701191799) |

The delivery receipt records the later packaging/document commit separately. Firmware, source, evaluator and their receipts retain the compiled commit above. An updated report is not evidence that an earlier image was rebuilt.

**Final hosted qualification completed successfully: 44/44 jobs, including 39/39 pinned ESP32-S3 firmware builds, Linux and Windows native/evaluator regression, the portable Windows application, long numerical populations and available historical-byte recovery.** The two additional exact-source foundation and UDP regression workflows also completed successfully. This is compilation and hosted engineering evidence; no physical board pass is implied.

The owner package contains all 39 firmware configurations, including ordinary Source controls, both experimental duplex roles and an isolated no-prefill receiver control. Each includes the application, ELF, map, generated sdkconfig, resolved profile, source/tree receipt and compiled HID descriptor. It also contains the full Windows evaluator folder, exact source tree, generated WAV auditions, original numerical JSON/CSV evidence, available historical recordings and physical handover.

The package verifier checks every input artifact archive against its published SHA-256, then checks the app, ELF, map, sdkconfig, profile and HID hashes against each build receipt. It binds artifact names to the successful target-job labels and verifies the complete Windows application file list. The manifest and PowerShell verifier cover every delivered file. No board operation is part of this verification.

## What changed in production firmware

The receiver now has an opt-in adaptive transport with bounded service, delay-quantile observations, explicit startup/priming/active/disturbed/recovering states and separate packet-ownership accounting. It reuses the existing 16-slot packet store. Native sizeof measurements report 640 bytes for its controller and 15,680 bytes for the existing packet store; target symbol sizes are recorded independently in the image receipts. It uses fixed storage without allocation while streaming.

The controller keeps the ASRC ring target separate from the packet reserve. It serves at most two packets per turn. Reserve increases occur promptly when observations warrant them; decreases occur one packet at a time after five quiet seconds. The ring is protected by a post-read safety floor, rather than waiting for occupancy to exceed the ASRC's pre-read target. A larger reserve is accumulated only when doing so can preserve playout.

The ASRC implementation now offers rounded Q32 linear interpolation, fixed-point cubic interpolation and short 8- and 16-tap fractional-delay FIR kernels. Their actual C readers, saturation and phase accounting are tested against independent numerical references. Both FIR coefficient tables together occupy 6,240 read-only bytes. Linear remains available as the reference.

The phase-assisted observer uses a coherent source/demand frontier and callback-start time. Preferred STABLE observer profiles retain the coarse demand frontier; callback-time projection is a separate experiment. Stable, tracking, phase-assisted and gentle-servo alternatives are separately selectable. A further switch restores predecessor v2 controller dynamics inside the new reader, allowing control changes to be separated from interpolation changes.

The actual pinned UAC component now supports independent corrections for pending-block generation ownership, preservation of partially accepted microphone suffixes, appropriate ISR/task synchronization, demand-driven production, centered FIFO refill and first-activation format publication. A separate bounded hybrid policy permits capacity refill for 250 ms after microphone producer demand remains unmet for 3 ms. It is disabled in the preferred clean-path profiles.

An opt-in Source speaker handoff divides the existing 4,312-byte PCM buffer into two owned slots. The interrupt path cannot overwrite a slot while the task callback owns it; pressure and epoch crossings remain counted. This does not claim zero total runtime overhead: control state and scheduling still require target measurement.

The main firmware wires these components into real RX and TX adapters. It restores selected controller policies after resets, takes transport and ring snapshots under separate locks, and uses a static task mutex for the advanced ASRC. The legacy paths remain independently buildable.

No default protocol replacement, FEC, HID redesign, PSRAM requirement or mandatory host application was introduced. Reports 1–8 retain the authenticated 79-byte descriptor, SHA-256 6552898b2396a5cad9a6af218c7a7bb9c64d19bd34c7bbc8ec60a605c003531e. The PCM contract remains stereo, signed 16-bit, 48 kHz. Ordinary microphone prefill remains enabled.

Exact selectors and ownership details are in the [profile guide](https://github.com/techrote/WiDAC-ESP32S3-SDR/blob/436e605ad0d107809cf047ad8a152b01bd86069f/experiments/widac/audio-udp/firmware/ADAPTIVE-PROFILES.md) and [USB service audit](https://github.com/techrote/WiDAC-ESP32S3-SDR/blob/436e605ad0d107809cf047ad8a152b01bd86069f/experiments/widac/audio-udp/firmware/USB-SERVICE-AUDIT.md).

## Causal findings that changed the design

### Queue starvation can occur without injected network loss

The early adaptive policy generated 874 gaps and rejected the corresponding late packets in a 120-second jitter population with no injected packet loss. Its ring hard-zero count was zero because generated missing-packet PCM still filled the ring. That result is a continuity failure.

The original hold rule depended on ring occupancy reaching above the pre-read target. The ASRC removed that excess phase, allowing the requested queue cushion to drain. Raising the nominal buffer request did not fix this mechanism. The guarded post-read policy removed those 874 gaps in the standalone comparison, at a measurable latency cost. It then required separate testing with the actual source ASRC, microphone producer and USB packetizer; standalone success did not automatically transfer to the integrated system.

### USB production policy can bias the clock controller

The coupled model uses production C audio cores and the pinned TinyUSB 47/48/49-frame packet policy, while abstracting the surrounding USB and host schedule. Capacity-only microphone production encouraged an apparent USB rate offset around +1,893 ppm in one nominal population. The observer/control path then approached its limit; an opposite-clock case produced hard zeros. Replacing only the packetizer with fixed 48-frame transfers removed that interaction in the counterfactual experiment.

Centered refill removed this bias in the selected modeled cases. This is a supported causal result within the model, not a measured Windows USB clock correction. The separate hybrid policy improved recovery from producer-task stalls, but intentionally allows a larger temporary FIFO fill.

### Better clock estimates did not guarantee better continuity

The coarse tracking observer failed its unchanged accuracy criterion: a 400 ppm truth produced a final estimate near 38 ppm, an error of approximately 362 ppm against the predeclared 200 ppm limit. That candidate remains rejected.

The phase-assisted observer reduced variable-drift estimation error substantially: the matched 120-second variable-drift comparison reduced p95 error from approximately 531 to 212 ppm and RMSE from 334.5 to 143.2 ppm. The phase path's two-hour values are 214 ppm p95 and 132.08 ppm RMSE. However, continuity depended on controller dynamics and resets. With v2 dynamics in the two-hour clock comparison, the phase path produced 88 hard zeros versus 66 for v2 under variable drift, and 241 versus zero during repeated resets. It modestly improved one severe interruption case. The direct v2-dynamics reader matched the actual predecessor's accounting and correction results across the eight clock scenarios.

The gentle-servo alternative is retained as a negative result because smoother correction did not compensate for larger continuity failures. Observer accuracy, correction smoothness and source-data delivery are separate measurements.

Sources: the [transport laboratory and retained negatives](https://github.com/techrote/WiDAC-ESP32S3-SDR/blob/436e605ad0d107809cf047ad8a152b01bd86069f/experiments/widac/audio-udp/renaissance-lab/transport.md), [complete DSP qualification receipt](https://github.com/techrote/WiDAC-ESP32S3-SDR/blob/436e605ad0d107809cf047ad8a152b01bd86069f/experiments/widac/audio-udp/renaissance-lab/dsp_qualification_006.json), and subsequent matched 007/009 artifacts.

## Matched integrated trade-offs

The following 60-second cases use the same input populations on Linux and Windows. All **516 coupled rows** and all **140 standalone transport rows** matched across operating systems. All 502 prior 007 coupled rows and all 41 prior two-hour coupled rows also reproduced exactly. Fourteen new short cases and three new two-hour cases isolate the 1,200-frame resilient target.

These latency values are **modeled source-USB-to-host time**, tracking the leading supported input through the two ASRCs and modeled FIFOs using packet-granularity tags. They exclude real application and WASAPI buffering; physical application-to-application latency also depends on those host queues. The model assumes a 100 microsecond microphone-task notification delay. Median and p99 are lower bounds in 1 ms histogram bins. They are not physical Windows audio latency measurements. The last column is receiver ring starvation only; generated missing-packet PCM remains separately counted.

| Actual firmware profile | Nominal median / p99 / max, ms | Jitter generated gaps, packets | 30 ms network stalls: ring hard zeros, frames | Loss/burst case: ring hard zeros, frames |
|---|---:|---:|---:|---:|
| original | 72 / 75 / 76 | 0 | 0 | 409 |
| clock-v2 | 77 / 80 / 81 | 0 | 0 | 1,414 |
| balanced-centered | 64 / 71 / 71 | 16 | 412 | 0 |
| resilient-centered | 79 / 86 / 86 | 0 | 0 | 0 |
| balanced-v2 | 64 / 71 / 71 | 9 | 477 | 0 |
| resilient-v2 | 79 / 86 / 86 | 0 | 0 | 0 |
| **resilient-1200-centered** | **74 / 81 / 81** | **0** | **0** | **0** |

Every listed loss/burst case still contains **105 generated gap packets**. Zero ring starvation does not mean those source packets arrived. The centered integrated cases also retain one generated packet gap in the 30 ms network-stall case. Priming zeros, deliberate silence, source-ASRC underflow, ring underflow and USB transfer uncertainty remain distinct in the original JSON.

The lower-latency balanced path sacrifices some jitter/stall tolerance. The 1,440-frame resilient path buys greater tolerance with approximately 15 ms more modeled latency than balanced; the selected 1,200-frame resilient candidate reduces that difference to approximately 10 ms. The new v2-dynamics balanced path reduces jitter gaps from 16 to nine but worsens stall hard zeros from 412 to 477. It also has 179 nominal near-limit callbacks in this short population, versus zero for balanced-centered. Here near-limit means an absolute correction of at least 1,990 ppm against the 2,000 ppm bound; it does not mean every observation hit the exact clamp. This does not support a universal v2-control upgrade.

The original periodic and clock-v2 paths exhibit 258 empty USB events in the partial-endpoint-acceptance scenario; the selected centered paths remove them in that model. This supports preserving partial microphone suffixes and separating producer work from actual FIFO acceptance.

A finite target isolation distinguishes queue reserve from ring size. Guarded 20 ms reserve with a 1,200-frame ring target produces no ring hard zeros in the nominal, variable-drift, jitter, 30 ms stall and loss cases; its nominal modeled latency is 74 / 81 ms rather than 79 / 86 ms at 1,440 frames. Conversely, guarded 10 ms with 1,440 frames still has 16 jitter gaps and 172 stall hard zeros. Extra ring occupancy alone does not supply the benefit of retained packet reserve.

**The lower target passed all three two-hour clock populations**: the two opposite ±200 ppm relationships and time-varying drift. Each retained zero packet gaps, source-ASRC and ring hard zeros, USB empty/underfilled transfers and ring drops. Modeled medians were 73 / 73 / 73 ms, p99 values 78 / 78 / 79 ms and maxima 79.403 / 81.956 / 81 ms. Near-limit correction callback counts were 0 / 152 / 0, using the ≥1,990 ppm definition above.

This result supports selecting resilient-1200-centered as the primary new physical candidate, with the 1,440-frame image retained as a one-factor control. It does not remove the interruption and lifecycle limits. Its fourteen short cases retain 56 empty USB events during the isolated microphone-task stall, 118 in the phase-zero clustered task-stall case, 246 Source-ASRC hard-zero frames outside the supported clock range and 641 preceding-epoch FIFO frames in the lifecycle scenario. Its default-prefill first 10 ms slice remains silent. The one network-stall gap and 105 loss/burst gaps remain counted.

### Interruption recovery remains a separate choice

In the ten-phase clustered microphone-task interruption pool, centered production has 1,385 empty USB events; the hybrid policy reduces this to 1,025, a 26.0% reduction, with no additional ring hard zeros and no nominal activations. Two phases show no improvement. Always-capacity production gives 925 events in this pool, but its independent sustained clock-bias failure prevents treating that as an overall win.

Hybrid refill increases modeled callback-to-host maximum residence from 6.9 to 12.9 ms. Its balanced source-USB-to-host maximum falls from 134 to 103 ms during those interruptions, because recovery improves. These are different latency components and should not be conflated.

This population is the guarded balanced/resilient centered pipeline with the stable observer and hybrid refill enabled. It does not qualify the v2/no-observer-plus-hybrid combination or transfer automatically to the isolated usb-demand-hybrid profile. The matching opt-in image is separately identified in the final index.

The final coupled long job contains **44 two-hour cases plus 451 one-minute cases**, or **95.5167 aggregate virtual hours**. The separate transport job contains 18 two-hour cases plus 140 two-minute cases, or 40.6667 virtual hours. The DSP clock job contains 96 two-hour cases, or 192 virtual hours. These are different deterministic populations; repeated operating-system and sanitizer executions are reproducibility checks, not extra independent scientific coverage.

Balanced-centered remains clean in its three two-hour clock cases, with modeled median 63 ms and p99 68 / 68 / 69 ms. Resilient-centered at 1,440 frames remains clean with median 78 ms and p99 83 / 83 / 84 ms. Clock-v2 is also clean in those three cases, but its medians differ substantially across clock relationships: 80 / 57 / 67 ms. The selected new candidate therefore improves consistency within these modeled populations; it is not lower latency than every reference in every clock relationship.

Native transport recovery intervals have different endpoints: references end at the next non-underflow callback, while new modes also require a healthy state with eight valid packets and 200 ms quiet. Those intervals cannot support a direct cross-profile recovery-speed ranking.

Full rows, occupancy traces, recovery intervals and negative cases are retained in the coupled and transport artifact JSON/CSV files. The [007 selection receipt](https://github.com/techrote/WiDAC-ESP32S3-SDR/blob/436e605ad0d107809cf047ad8a152b01bd86069f/experiments/widac/audio-udp/renaissance-lab/transport-selection-007.json) contains both the short comparison and all 41 two-hour coupled cases from 007. The lower-ring configuration adds its separate final cohort. The final 007 and 009 selection receipts are included under docs/final-selection in the owner package, with their documentation commit recorded separately from the exact compiled source.

## Isolated receiver-kernel quality, cost and auditions

**Measurement scope:** the spectral table and processed WAV auditions measure one isolated interpolation kernel at prescribed rate offsets. These kernels are selectable on the receiver. Ordinary Source packet production still uses the legacy Q16 linear ASRC with a 720-frame target, so the complete forward path contains two successive conversions. The rounded-linear table row is a separate new Q32 implementation and does not characterize the legacy Source stage. FIR16 cannot restore information already attenuated or distorted upstream. The coupled laboratory executes both production stages for timing and continuity, but does not establish their combined spectral quality or audibility.

The independent isolated-kernel oracle compares 240,000 PCM samples per kernel, 960,000 total. The actual ring-reader oracle adds 478,080 samples per kernel, 1,912,320 total. The complete corner population retains saturation and phase cases. Coefficient regeneration reproduces both FIR tables byte for byte, with exact Q30 DC sums at all 65 phases.

The spectral population covers seven tones from 80 Hz to 22,003 Hz, two rate offsets and four kernels. The following values are **ideal signal-relative error**, including gain, phase and interpolation error, at +900 ppm. More negative is better. They are not calibrated THD+N or a completed listening assessment.

| Kernel | 997 Hz error, dB | 6,001 Hz error, dB | 16,001 Hz error, dB | 20,003 Hz error, dB | Linux host median ns/stereo frame |
|---|---:|---:|---:|---:|---:|
| Rounded linear | -56.17 | -25.10 | -8.79 | -5.39 | 4.827 |
| Cubic | -85.59 | -42.09 | -12.88 | -7.08 | 9.990 |
| FIR8 | -57.73 | -48.43 | -56.23 | -13.31 | 22.756 |
| FIR16 | -65.14 | -77.26 | -43.71 | -60.12 | 34.328 |

The cost measurements are nine one-million-frame trials from the unsanitized 007 Linux host run. They show relative host cost, not ESP32-S3 cycle counts or real-time margin. Actual target callback/lock histograms and heap/stack observations are implemented for the physical campaign.

FIR16 performs much better near 20 kHz but is worse than cubic at 997 Hz and worse than FIR8 around 16 kHz. At 22,003 Hz it still has approximately 1.44 dB gain loss and -13.31 dB ideal-relative error. At 997 Hz the dominant residual is about -94.37 dBc for cubic versus -68.43 dBc for FIR16; at 20,003 Hz those values reverse to approximately -6.92 and -61.92 dBc. A higher tap count is not a universal improvement. Cubic and FIR interpolation can overshoot full-scale input and deliberately saturate; the corner tests validate that behavior rather than promising clipping-free full-scale content.

These are short fractional-delay ASRC kernels. The tested near-band-edge response and residual spectrum do not establish arbitrary wide-ratio conversion or comprehensive near-Nyquist alias rejection. There is no justified claim of perceptual transparency on the boards.

### Listening material and recovery limits

The generated audio directory contains speech, music-like multitone material, impulses, sweeps, transients, stereo phase material and frequency-switch cases. The speech generator/version and source WAV hash are recorded; the 007 speech source remains 572adf53ccc80b040c56d223a2e4a2e20c27bf70bd84cf2f305d9e3aea72a095.

Begin with the cubic and FIR16 sweep WAVs, then the matching music WAVs. All processed resampler auditions use the same +900 ppm ratio. The source WAV has a different intended time/pitch coordinate, so a direct raw sample comparison to it is not an error oracle.

For recovery, compare speech_stereo_source.wav, speech_stereo_hard_zero.wav, speech_stereo_recovered.wav, speech_stereo_recovered_guarded_ar2.wav and speech_stereo_recovered_hold_fade.wav. Repeat with music and frequency-switch material. The controlled interruptions are 1 ms at one second, 5 ms at two seconds and 30 ms at three seconds; the last speech gap falls in silence.

The recovery implementations preserve stereo coordination, bounded continuation and an explicit separation between unavailable input, generated concealment, hard zeros and modified resumed samples. They reduced measured return-boundary error in some fixtures while worsening source-relative error inside the gap; no listening assessment was performed. In the 1 ms speech gap, guarded recovery has approximately 13,146 LSB RMSE versus 8,205 for zeros; its return interval improves from approximately 11,625 to 7,591 LSB relative to the AR2 reference.

For the physical quality comparison, render the common unprocessed source fixtures through the same authenticated Source image and host settings, changing only the receiver profile. Compare balanced-centered with fidelity-centered, or balanced-v2 with fidelity-v2, using speech_stereo_source.wav, music_stereo_source.wav and sweep_stereo_source.wav. Keep processed kernel auditions for separate offline listening: using them as physical input would add another conversion. Complete-chain frequency response, distortion and perceptual transparency remain unqualified.

The six guarded-mode auditions produced no additional guarded rejections. Base AR2 readiness/fit gates did select hold: guarded held-event counts are 0, 0, 3, 3, 1 and 1 across music, sweep, transients, impulses, frequency-switch and speech. Zero added guarded rejections means the stricter checks did not reject an otherwise-valid base fit. The measured change therefore supports the return-fade result, not demonstrated added confidence discrimination. The current AR2 coefficient limit also prevents faithful sinusoidal continuation below approximately 492 Hz. Its actual contribution to the recorded speech errors is unmeasured; it is a follow-up hypothesis, not an established causal diagnosis.

Packet recovery therefore remains off in clean-path profiles. ASRC ring recovery remains off throughout the current firmware profiles so Report 6 retains its historical hard-underflow meaning. Concealment never converts missing source data into successful delivery.

The source-backed [DSP receipt](https://github.com/techrote/WiDAC-ESP32S3-SDR/blob/436e605ad0d107809cf047ad8a152b01bd86069f/experiments/widac/audio-udp/renaissance-lab/dsp_qualification_006.json), generated quality.json and later artifacts retain all errors, spectral rows, recovery intervals and host cost distributions.

## Real-time resources and implementation limits

The compact one-way receiver removes the unused TX ring and saves exactly **16,392 bytes of linked BSS** in the matched target experiment. Each reference stereo PCM16 ring contains 4,096 frames plus its two indices. The compact configuration is incompatible with duplex, which reuses both rings. This option remains independently controlled.

The selected 009 resilient-1200-centered image reports **97,776 bytes** of named linked DRAM data plus BSS and an 823,728-byte application. Its application SHA-256 is edb2a687115c9a11c60d0808527c3df28dc8f660b4fb7a9ac3b6469936eb9e6a; its ELF SHA-256 is e695679204715b9afebb046a25485542b1ed66ba712f570be1efcade772ade59. These identify the compiled specimen, not an installed board.

The 007 v2-based balanced/resilient/fidelity target receipts report 97,064 bytes for named linked DRAM data plus BSS. The earlier 006 duplex Source and Sink report 97,800 and 98,056 bytes respectively. These are static linked sections, not peak SRAM. The final FIRMWARE-INDEX.json provides the exact values for each delivered image; do not add linker overlay/dummy sections as if they were separate RAM allocations.

The reverse task reserves an additional 8,192-byte stack at startup. UAC buffers, Wi-Fi/lwIP state, task stacks and allocator overhead remain outside static section totals. No image assumes PSRAM. Actual internal-heap minimum, stack minima, callback wall time and lock wait/hold distributions remain physical measurements.

Optional runtime diagnostics use bounded fixed-bin histograms and approximately ten-second task-side logs. They distinguish missing observations from zero cost. Histogram wall time includes preemption and interrupts, so it is not a cycle-accurate kernel benchmark. Ordinary streaming uses no newly introduced application allocation in its active DSP/transport loops; that statement does not cover internal network-stack allocation.

### The remaining stale-audio boundary is explicit

Generation fencing prevents a stale pending block from being treated as current input. It does not retract samples already accepted into TinyUSB's microphone FIFO, a submitted DWC2 packet or host buffers.

The public TinyUSB clear resets both FIFO indices. The component's lock does not serialize all class-owned linear reads, reset/alternate-setting clears and existing prefill writes. Its completion callback is also too late to retract the next packet already submitted by the class. A speculative application-side FIFO clear was therefore not enabled.

The audit records a finite follow-up: an opt-in, pinned class-consumer hook with producer quiescence, real class/IRQ/reset fixtures, preserved initial prefill, and separate software-discard versus already-queued accounting. Current physical reconnection evaluation must still look for stale waveform data rather than treating a clean epoch counter as proof that host buffers were cleared.

## Implemented bidirectional experiment

The reverse path is compiled and wired into both ESP32-S3 roles. Source capture uses the previously unused RX ring; Sink playback feeds the previously unused TX ring. It uses the existing packet framing on separately identified reverse UDP port 49001, experiment version 1, with generation-fenced sockets and bounded receive/service/transmit work. It is disabled by default.

The actual firmware adapter validates callback lengths and alignment before touching memory, uses a zero-wait callback lock, rejects old socket generations, and retains explicit counters for generation changes around send/receive. Reverse capture's target is 1,200 frames; reverse source ASRC's target is 720. These are distinct from the Source's forward profile metadata.

The real C core and adapter fixture pass on Linux and Windows. The 007 core population performs 12,984,429 ownership/boundary assertions and the adapter fixture 1,256. Nominal cases that activate and reset at the first capture after the explicit 250 ms warmup have zero ring hard zeros, generated gaps and resynchronization gaps, while retaining 1,920 priming-zero frames per lane. Fault cases preserve 43 injected/generated loss gaps, 1,162 source-underflow frames and lifecycle-generated silence. The earlier active-without-consumer stress still records 32 resynchronization-missing packets per lane.

The active combined UAC descriptor advertises the speaker's master mute/volume Feature Unit; it does not advertise microphone capture gain or mute. Source reverse capture therefore does not apply unrelated speaker gain. Sink reverse playback applies the component's speaker gain/mute once before reverse packet production. This was checked in the actual descriptor and adapter source; Windows control behavior remains a physical check.

These are scoped host executions of production code. They do not measure two-board Wi-Fi contention, RF airtime, target CPU loading or physical full-duplex continuity. The separate fair-work scheduler laboratory also does not imply that every production reverse task uses that scheduler.

## Windows evaluation tools and preserved physical evidence

The portable Windows application opens recordings and receipts, produces JSON/HTML reports and compares full-window waveform observations, startup slices, original trial decisions, timing observations and spectral residuals. It supports PCM16 stereo/48 kHz RIFF and extensible PCM input. It memory-maps recordings and bounds working windows.

The frozen EXE is executed in hosted Windows against PCM, the historical failing lifecycle receipt, desktop widget initialization and an off-grid sine fit. The later low-frequency regression repairs a real bias in raw correlation ranking: a 20.043 Hz tone could otherwise refine inside a bracket excluding the true frequency. The corrected coarse search uses least-squares explained energy from the same sine/cosine/DC basis, followed by the bounded local refinement.

Tone fitting uses complete 250 ms windows, including the beginning of the recording, and a declared ±3 Hz search. The final partial window is not tone-fitted; waveform metrics still include every frame. Silent and search-boundary windows are identified explicitly. Residual is not calibrated THD+N. File alignment reports file-coordinate lag and relative clock slope; unsynchronized observations do not become physical latency.

The new physical duplex PowerShell runner validates four distinct endpoints belonging to the expected two USB composites, checks HID roles, verifies clean duplex build receipts and matching app-only installation receipts, and preserves all four exact input receipts in its evidence directory. It retains independent forward 997 Hz and reverse 1,499 Hz capture files and common-host QPC interval overlap. That overlap establishes the observed concurrent capture interval, not source delivery or end-to-end latency. Every duplex receipt retains physical HOLD.

The runner starts and stops only its own processes. It does not flash, open a COM port or change radio settings. Its physical path has not been executed in the cloud; Windows tests cover syntax, pure policy, receipt packaging and failure cases.

### Historical failures were retained

The R18–R28 source lineage and predecessor implementation remain preserved. Seven accessible historical archives were reverified, including original source/evidence ZIPs and exact-source image archives; six original WAVs were reanalysed without replacing their original outcomes.

The large original R26 five-minute/lifecycle release assets could not be downloaded with the available cloud connection's permissions. Their published metadata, hashes and existing receipts are preserved. The offline recovery tool accepts already available original ZIPs and verifies indexed filenames, lengths, SHA-256, CRC and member paths before analysis. Missing originals remain incomplete evidence.

The historical record still contains:

- The five-minute 997 Hz capture of 14,401,920 frames with no reported host position discontinuities, host service misses or invalid/lost UDP datagrams, but a failed strict startup window.
- Fifteen passes and five failures in the 20-cycle lifecycle campaign, with 19 silent first 10 ms slices.
- A separate two-underflow observation totaling 347 generated zero frames without reported UDP loss.
- The fact that ASRC prevents naive bit-exact PCM correspondence from serving as a general packet-loss oracle.
- The corrected R27 image identity, distinct from the earlier wrong-network-tag binary, without inventing an installation or physical pass.

A green reanalysis process does not overwrite those negative outcomes. The evaluator returns an adverse exit code for inherited failures.

### Original startup acceptance remains unchanged

The R27 gate still permits at most two silent first 10 ms slices in 20 cycles, requires every cycle to meet the original first-window policy, and admits no new steady hard underflow, FIFO starvation, host/USB discontinuity or UDP loss. The original bounded prefill allowance remains 960 frames across at most two events, with one separate 480-frame session-reset allowance.

The revised policy binds every relevant diagnostic row to the declared target, callback length and accepted version, and compares first-read occupancy to that declared target. It does not enlarge silence allowances when a candidate uses a larger ring.

The newly compiled no-prefill control is compared with the same-source original-RX image. Their resolved profile manifests must match, and the normalized sdkconfig difference must consist only of UAC_MIC_PREFILL_ON_START changing y to n. This is a new controlled specimen, not the historical R27 binary or an unrecorded historical pass.

Sources: [historical archive index](https://github.com/techrote/WiDAC-ESP32S3-SDR/blob/436e605ad0d107809cf047ad8a152b01bd86069f/evidence/widac-audio-udp/adaptive-wireless-audio-002/historical-assets.json), [verified available-byte receipt](https://github.com/techrote/WiDAC-ESP32S3-SDR/blob/436e605ad0d107809cf047ad8a152b01bd86069f/docs/widac-renaissance-002/historical-byte-recovery-004.json), and the exact-source CODEX-HANDOVER.md.

## Qualification scope and retained validation failures

| Final 009 evidence | Result and scope |
|---|---|
| Pinned ESP32-S3 builds | 39/39 successful target configurations; exact app/ELF/config/profile/HID receipts |
| Overall Renaissance workflow | 44/44 jobs successful |
| Additional regression | [Foundation](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48704598065) and [UDP audio](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48704598011) workflows successful on the same source; individual skipped jobs remain recorded |
| Windows/Linux evaluator regression | 20 tests on each operating system |
| Pinned UAC production fixture | 13 cases / 30,435 assertions on each OS, plus fatal sanitizer execution |
| Windows startup policy | 23 checks |
| Windows duplex policy | 25 checks |
| Coupled pipeline | 516 matched short rows per OS; 451 sanitizer rows; 44 two-hour rows |
| Reverse production core | 12,984,429 assertions; separate adapter fixture 1,256 checks |
| DSP interpolation | 960,000 isolated-kernel and 1,912,320 actual-reader sample comparisons |
| DSP spectral/recovery | 56 spectral rows and 18 recovery-mode/stimulus rows |
| Long DSP clocks | 96 × two hours |
| Long standalone transport | 18 × two hours, plus 140 × two minutes |
| Portable Windows executable | Frozen application, PCM analysis, off-grid fit, desktop initialization and retained historical failure executed successfully |

Fatal AddressSanitizer and UndefinedBehaviorSanitizer checks are applied to the actual C laboratory and adapter populations. The earlier 007 strict cohort also completed all 41 jobs, including 36 target builds. The superseded 008 run was cancelled when the final 009 cohort began; it is not counted as an additional completed qualification.

The laboratories use actual target-oriented C kernels and real firmware adapter sources, with deterministic models around hardware-facing boundaries. Tests cover independent ±200 ppm clocks, larger asymmetric rates, time-varying drift, packet loss/duplication/reordering, correlated stalls, source and endpoint resets, sequence/time wrap, partial FIFO acceptance and bounded ownership. The 5/10/20/40 ms reserves and finite ring-target population expose latency costs rather than silently selecting an unlimited buffer.

Successful hosted jobs mean their declared engineering gates passed. They do not mean every experimental candidate met its quality goal. The coarse observer accuracy rejection, gentle-servo continuity regressions, capacity-refill clock interaction, original startup failures, low-target fault trade-offs and adverse recovery samples remain explicit.

Two validation defects were corrected and their weaker historical evidence remains scoped. Earlier sanitizer runners could capture recoverable UBSan output while returning success; current runners make sanitizer findings fatal. Checkpoint 005 also imported an old packet-recovery fixture, so three labels exercised the default mode rather than three distinct modes. Checkpoint 006 corrected the fixture and verified the actual compile-time mode, and subsequent strict runs exercised all three algorithms.

The original Windows reverse fixture initially failed because its test stubs relied on missing POSIX declarations. The corrected portable stubs and invalid-length sentinel tests now run in both operating systems. This was a host-fixture defect, not a claimed physical audio failure.

## Reproducing the engineering evidence

Use the exact compiled source revision above. The final workflow records the commands, pinned dependencies and result paths, including separate unsanitized and fatal-sanitizer populations. The source archive contains the same files used for compilation; external ESP-IDF acquisition remains pinned to the listed commit.

The laboratory directory is experiments/widac/audio-udp/renaissance-lab. Its documented runners build the actual production C components and emit machine-readable case rows, occupancy traces and summaries. The final transport selection JSON records both the retained 007 rows and the new lower-target comparisons. Consult its manifests before comparing timings: different host hardware or sanitizer instrumentation changes host cost.

For firmware, use the profile guide and workflow's exact role/profile flags. Begin with a clean generated sdkconfig. The no-prefill control uses the existing R27 overlay in addition to the normal defaults; the package verifies that only CONFIG_UAC_MIC_PREFILL_ON_START changes. The delivery factor receipt separately verifies the 1,440-to-1,200 ring-target pair, centered-to-hybrid USB pair and reference-to-owned Source handoff pair. These are actual compiled differences.

The Windows executable is 4,614,673 bytes with SHA-256 9260aa0aee0621928dc8eb4b2b26406683ba9d8fa1f7af7ee37835e823360669. Keep its complete accompanying _internal directory. Launching the offline evaluator does not open physical audio endpoints; the separate PowerShell capture runners are for the authorized local campaign.

## Next physical work

Use CODEX-HANDOVER.md in the owner package. It preserves Blankie as Source and pink-marked Sharpie as Sink, current local authorization, COM16/COM27 exclusions, the unrelated COM13 SDR device, application-only installation/readback and existing restoration requirements. Historical COM and endpoint identifiers are not reused as current discovery.

The finite order is the corrected historical R27 investigation, R28 underflow tracing, matched original/clock-v2/selected receiver trials, repeated capture lifecycle and reconnect tests, speech/music/transient quality comparisons, calibrated timing observations, a sustained finalist run and then the separately identified duplex experiment. Each stage retains the entire startup window, the original verdict, actual image identities and adverse repeats.

The no-prefill and hybrid controls answer specific causal questions. Neither is a new default. Test ordinary application audio with the evaluator closed. Where an already authorized second USB host is available, a matched cross-host run can examine independent host clocks; same-host QPC overlap alone does not qualify that deployment.

Target execution time, peak SRAM, real Wi-Fi contention, physical startup, absolute end-to-end latency, audibility and full-duplex reliability remain unmeasured by this cloud mission. The delivered code and tools make those questions directly testable. Physical acceptance, merge and release promotion remain withheld.


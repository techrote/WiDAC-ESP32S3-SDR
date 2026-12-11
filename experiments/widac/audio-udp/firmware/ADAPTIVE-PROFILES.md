# Renaissance firmware profiles and resource qualification

Experimental / Draft / HOLD. These are implemented compile-time alternatives.
No profile has physical board acceptance. The unchanged PCM contract is 48 kHz,
two channels, signed PCM16. HID report descriptors and Reports 1–8 retain their
existing layouts. The profile selector never changes the microphone prefill
Kconfig setting, country/channel choice, pairing settings or packet wire format.

## Reproducible selection

Use the pinned ESP-IDF 5.5.6 commit
`880a203ae603d08a94d06aa01e0d6761958e5e9e`. In a fresh build directory, select
`-DWIDAC_ROLE=rx -DWIDAC_RX_PROFILE=<name>` with idf.py, or use the existing
Windows build.ps1 with `-Role rx -RxProfile <name>`. The previous
`-DWIDAC_RX_CLOCK_V2=ON` / `-RxClockV2` switch remains an alias from the
original selector to clock-v2.

The generated widac-profile.json records resolved behavior. receipt.py checks
its numeric fields against the actual compiler invocations for main.c and
usb_device_uac.c, then records source commit/tree, sdkconfig, manifest, ELF,
map and application hashes. A label without those checks is insufficient.
Keep R27 no-prefill as an independent sdkconfig overlay; ordinary builds retain
the original prefill default. Do not combine changes when assigning causality.

## Implemented single-factor controls

All rows use the existing packet format. A fixed packet path means the original
legacy service for original and predecessor bounded service for the other
non-adaptive rows. Ring targets are pre-read occupancies, not total latency.

| Profile | Ring target frames | Ring reader / interpolation | Observer / servo | Jitter and USB differences |
|---|---:|---|---|---|
| original | 960 | R28-equivalent legacy / linear | off | Legacy packet service, original periodic UAC |
| clock-v2 | 1200 | Predecessor Q32 PI / linear | off | Predecessor bounded packet service; original UAC |
| compact-rx | 1200 | Same as clock-v2 | off | Omits only unused RX-side TX ring |
| linear-v3 | 1200 | Adaptive reader / improved fixed-point linear | off | Control for new controller/rounding |
| estimator | 1200 | Same as linear-v3 | original stable observer, original phase gains | Fixed packet path; original UAC |
| estimator-q16 | 1200 | Same as linear-v3 | stable window with fractional observer smoothing | Otherwise estimator |
| estimator-tracking | 1200 | Same as linear-v3 | shorter tracking observer window | Otherwise estimator |
| estimator-phase | 1200 | Same as linear-v3 | tracking plus callback-phase observation | Otherwise estimator-tracking |
| observer-servo | 1200 | Same as linear-v3 | original stable observer, gentle phase servo while valid | Otherwise estimator |
| resampler | 1200 | Adaptive reader / cubic | off | Compare with linear-v3 for kernel effect |
| resampler-fir8 | 1200 | Adaptive reader / eight-tap fractional FIR | off | Same controller and USB as resampler |
| resampler-fir16 | 1200 | Adaptive reader / sixteen-tap fractional FIR | off | Same controller and USB as resampler |
| jitter | 1200 | Predecessor Q32 PI / linear | off | Adaptive packet reserve, minimum 10 ms |
| lifecycle | 1200 | Predecessor Q32 PI / linear | off | Pending-block generation fence, periodic production |
| usb-demand | 1200 | Predecessor Q32 PI / linear | off | Lifecycle fence plus capacity-gated production |
| usb-demand-centered | 1200 | Predecessor Q32 PI / linear | off | usb-demand plus centered FIFO low-water |
| diagnostic-centered | 1200 | Predecessor Q32 PI / linear | off | usb-demand-centered plus optional runtime metrics |
| packet-recovery | 1200 | Predecessor Q32 PI / linear | off | Isolated stereo-coherent AR2 packet concealment |
| packet-recovery-hold | 1200 | Predecessor Q32 PI / linear | off | Held sample with bounded fade |
| packet-recovery-guarded | 1200 | Predecessor Q32 PI / linear | off | More selective prediction and bounded recovery fade |

The estimator profiles need the new observer implementation, including the
explicit profile initializer. The phase-servo flag is restored after every
ASRC reset; observer mode is retained across its generation resets.
estimator-phase adds a coherent timestamp to the actual callback demand frontier.
The observer projects only a bounded clock coordinate between callbacks; projected
frames are never reported as delivered PCM. Source/USB generation changes invalidate
the timestamp. This tests a proposed remedy for staircase aliasing in the short
tracking observer, whose failed coarse-frontier accuracy result is retained.

Comparing resampler directly to clock-v2 changes the controller as well as the
kernel. linear-v3 provides the necessary causal control.

The adaptive transport adjusts the packet-queue reserve only. It does not
move the PCM-ring target or change the ASRC ratio. Arrival observations are
taken before jitter buffering; output demand counts actual UAC callbacks.
Generation and ppm/valid snapshots are coherent, and an invalidation before
the ring read rejects the previous snapshot.

## Integrated experiments

integrated-low, integrated-balanced and integrated-resilient combine cubic
adaptive ASRC, the original stable observer, adaptive jitter, the USB generation
fence and capacity-gated demand. Their queue minima are respectively 5, 10 and
20 ms; ring targets are 1200, 1200 and 1440 frames. The adaptive ceiling is
40 ms. First queue priming also includes the current ring deficit so a reserve
is not immediately mistaken for an independently retained queue.

These are cumulative experiments, not selected physical winners. Centered
demand, fractional/tracking observers, gentle servo, compact memory and packet
concealment remain separately controlled until matched comparison supports
combining them. The capacity-driven USB/ASRC interaction is retained as negative
evidence. See USB-SERVICE-AUDIT.md and the coupled transport/USB laboratory.

## Packet and lifecycle accounting

The packet-recovery profile modifies generated missing-packet PCM before ring
admission. It owns a separate recovery state from the ASRC. Source missing,
generated-gap and receiver counters retain their original meanings. Recovery
signal state resets at the transport epoch while the selected algorithm mode
and lifetime recovery totals remain.
Optional clock logging exposes generated unavailable, concealed, hard-zero and
modified-valid frames. Those totals describe generated PCM, not host delivery.

ASRC ring recovery is off in all current firmware profiles. Report 6 hard ring
underflow remains hard generated zero. This deliberately prevents concealment
from silently changing a historical diagnostic meaning. UAC pending-block
accounting separately records production, acceptance, partial retention,
overwrite/epoch discard and generation changes during FIFO copy. Already queued
USB/host bytes are not retractable by a pending-block fence.

## Internal SRAM and task cost

The reference declares two 4096-frame stereo PCM16 rings. Each consists of
16384 sample bytes and two 32-bit indices: 16392 bytes before linker placement.
On a one-way RX build the TX ring is not used after initialization.
compact-rx removes that one allocation. `-DWIDAC_RX_COMPACT_RAM=ON` or
`-RxCompactRam` can independently apply the same omission to a new RX
experiment, but cannot modify original, clock-v2 or TX reference allocations.
It is incompatible with `WIDAC_DUPLEX_EXPERIMENT`, which needs the otherwise
unused ring. The receipt records named ELF object sizes and rejects a compact
image that still contains s_tx_ring. Compare matched linked DRAM sections to
measure the actual saving; do not infer it from host sizeof alone.

The SuperMini configuration does not enable PSRAM. Typical application task
reservations are 6144 bytes each for receiver/playout, 4096 for Wi-Fi diagnostics,
3072 for HID status, and 4096 each for the UAC microphone, speaker and TinyUSB
tasks. These exclude system tasks, heaps, network buffers and allocator overhead.
Receiver/playout run at priority 7 on core 1; UAC/TinyUSB defaults are priority 5
with no fixed affinity; status is priority 4 on core 1. The pre-existing source
UDP task is priority 4 on core 1. Advanced ASRC uses a static, priority-inheriting
task mutex; reference/v2 retain the historical critical section. The actual
hold duration remains a target measurement.

ELF SHF_ALLOC records include dummy address-overlay sections. Do not sum every
record as SRAM use. Use the named .dram0.data/.dram0.bss and actual IRAM sections,
the IDF memory report and runtime internal-heap data. Read-only coefficient
tables are flash data unless the map demonstrates a copied placement.

## Optional runtime observation

diagnostic-centered enables the same instrumentation available independently as
`-DWIDAC_RX_RUNTIME_METRICS=ON` / `-RxRuntimeMetrics`. It is off by default.
There is no new HID report and no ISR logging. A fixed eight-bin histogram
records callback wall time and ring-lock wait/hold wall time. Upper bounds are
10, 25, 50, 100, 250, 500 and 1000 microseconds, followed by an unbounded bin.
The histogram update has at most seven threshold comparisons and one atomic
increment; no allocation or retry loop. All counts wrap modulo 2^32. Snapshots
are independent atomic reads and may straddle a sample. Historical callback
maximum diagnostics remain available in Report 6.

Every roughly ten seconds the status task prints these histograms and internal
8-bit-capable heap free/minimum values, plus receiver, playout, microphone and
status stack minimum free bytes. The microphone handle is learned from its
actual callback; mic-known=0 means its stack value is unavailable. ESP-IDF's
pinned task.h explicitly defines stack high-water return values in bytes.
These durations include preemption and interrupts; they are not CPU cycles.
The callback histogram includes the same callback populations as existing
record_rx_callback; inactive early returns are outside that population.

Instrumentation and logging themselves alter timing. First compare diagnostic
and non-diagnostic images under the same owner-authorized campaign. No cloud
run has measured these target counters. Hosted compilation and native fixtures
establish build/API/logic evidence only.

## Physical handoff constraints

Begin with the owner's still-pending authorized R27/R28 source/image/startup
investigation. Preserve all historical full-window criteria and distinguish
the known installed archive from a corrected build that was not recorded as
installed. Then compare matched clock-v2 versus single-factor candidates before
a cumulative profile. Repeat lifecycle trials and retain first-read occupancy,
the first 10 ms, every generated-zero class, HID continuity and WASAPI position.

Use build receipts to bind each recording to the exact image and configuration.
Do not substitute the nominal ring target for the historical startup silence
allowance. Compare compact memory, runtime instrumentation and recovery
separately. The parent CODEX-HANDOVER.md owns exact board identities, excluded
ports, authorization and restoration instructions. This document does not
authorize flashing, RF activation, COM access or a physical PASS.

## Independent speaker handoff option

Both device roles accept `-DWIDAC_SPK_HANDOFF=ON` or `-SpeakerHandoff`.
The manifest and receipt record speaker_handoff and verify the main/component
compiler flags. It changes ownership of the existing speaker buffer without
adding PCM storage; it does not silently change an RX resampler or USB
microphone policy. Compare an otherwise matched TX reference with this flag
before interpreting a duplex experiment. It is not enabled by any existing
one-way profile.

The optional uac_device_spk_service_snapshot getter exposes bounded internal
diagnostics. See USB-SERVICE-AUDIT.md for the pre-existing IRQ/consumer race,
its independently injected fixture, full-slot pressure and the in-flight
lifecycle limitation. Reference image restoration and original default
behavior remain available with the option off.

## Disabled reverse-audio experiment

`-DWIDAC_DUPLEX_EXPERIMENT=ON` / `-DuplexExperiment` adds a version-labelled
reverse direction on UDP49001 while the original UDP49000 path and HID reports
keep their contracts. Both roles enable microphone epoch fencing, centered
demand and owned speaker handoff. The exact flags and compiled reverse adapter
are checked in the receipt. The option is off by default and incompatible with
compact RX allocation.

On the Source/TX board, the otherwise silent USB capture endpoint receives
reverse audio using the previously unused s_rx_ring and s_jitter. On the
Sink/RX board, the otherwise ignored USB playback endpoint sends reverse audio
using the previously unused s_tx_ring. Playback uses the existing mute/volume
gain policy. The reverse source and capture ring targets are independently
720 and 1200 frames. Existing microphone prefill remains unchanged.

Initialization precedes Wi-Fi and UAC activation. Stream and peer events fence
the reverse epoch; the Source microphone epoch getter also detects accepted new
reverse-source sessions. The adapter uses nonblocking callback ownership and
separate zero/rejection counters when it cannot acquire the core. Its single
8192-byte task, priority 3 on core 1, is additional task-stack memory; the two
PCM rings and source jitter object are reused rather than duplicated.

The reverse module retains source missing/generated-gap, ring hard-zero,
callback-lock zero/rejection, socket generation and post-enqueue epoch
observations. Reverse activation currently clears prebuffer and records resulting
startup zeros. Full-duplex airtime, contention, USB coexistence and continuity
remain separate physical qualification requirements. A successful pair of
target builds or independent one-way runs is not full-duplex acceptance.

## Centered guarded candidates for matched physical comparison

The later balanced-centered and resilient-centered profiles preserve the
earlier integrated-* profiles as independently buildable negative controls.
They implement the exact coupled-model configurations agreed with transport:
cubic kernel 1, original STABLE observer profile 0, normal adaptive PI
(phase-servo off), adaptive packet reserve with reserve_guard true, microphone
epoch fencing, demand gating and centered refill. Neither packet concealment
nor ring concealment is enabled; compact allocation remains off unless
independently requested.

| Candidate | Ring target | Queue minimum / maximum | Distinguishing behavior |
|---|---:|---|---|
| balanced-centered | 1200 frames | 10 / 40 ms | Guarded reserve plus centered UAC |
| resilient-centered | 1440 frames | 20 / 40 ms | Additional fixed ring and initial queue reserve |
| resilient-1200-centered | 1200 frames | 20 / 40 ms | resilient-centered with only the ring target reduced |
| fidelity-centered | 1200 frames | 10 / 40 ms | balanced-centered with FIR16 kernel 3 only |

resilient-1200-centered is a configuration-only ring-target comparison against
resilient-centered. It retains cubic interpolation, the original STABLE observer,
current adaptive-controller dynamics and the same guarded 20/40 ms queue settings.
The 240-frame target difference is 5 ms at 48 kHz; total pipeline latency and
fault outcomes must come from its matched short and long coupled populations.
It does not change a runtime algorithm or the existing resilient-centered profile.

All use the existing 10 ms gap wait, 5 s stable decay, 50 ms outage and 1 ms
margin. The PCM target remains fixed: queue reserve changes cannot retune the
ASRC setpoint. Physical strict startup acceptance and original 539-frame
microphone FIFO prefill remain unchanged.

The coupled model supports comparing centered demand against capacity-induced
USB rate bias, and guarded queue retention against a no-loss jitter failure.
It does not establish physical latency or continuity. In the first short
population balanced operation still produced generated gaps under jitter and
hard zeros during a 30 ms interruption; the higher-reserve candidate traded
more modeled latency for better interruption continuity. Retain those results
and long-run outcomes rather than replacing a missing-data counter with a PASS.
fidelity-centered needs its own coupled and target cost qualification; the
kernel-only mapping does not establish its real-time margin.

## Causal predecessor-control option

linear-v2-control differs from linear-v3 only by the adaptive reader's explicit
predecessor controller option. phase-v2-control differs from estimator-phase
by that same factor. The option restores predecessor P3/I3 dynamics and an
immediate bounded correction instead of the new reader's P3/I1 and correction
slew. Interpolation arithmetic, history and missing-source accounting still
belong to the selected adaptive reader; this is not a claim of identical PCM
bits to the historical linear implementation.

`-DWIDAC_RX_V2_CONTROL=ON` / `-RxV2Control` applies this factor independently
to an adaptive-reader profile, including cubic or FIR candidates. It is off by
default. Nonadaptive reader profiles and combinations with the independently
adverse gentle phase servo are rejected. The manifest and compiler receipt
record asrc_v2_control, and every ASRC lifecycle reset restores the selected
control flag. Direct and coupled matched populations must qualify it before
changing a selected candidate.

## Optional producer-starvation recovery window

usb-demand-hybrid is usb-demand-centered plus a bounded recovery window.
`-DWIDAC_RX_USB_HYBRID=ON` / `-RxUsbHybrid` applies the same factor to an
already centered, demand-driven, epoch-fenced configuration; other combinations
are rejected. The actual main/UAC compiler flags are checked in the receipt.
All selected centered and duplex configurations leave it off by default.
For the separately labelled balanced hybrid comparison, use
`-DWIDAC_ROLE=rx -DWIDAC_RX_PROFILE=balanced-centered -DWIDAC_RX_USB_HYBRID=ON`
or `build.ps1 -Role rx -RxProfile balanced-centered -RxUsbHybrid` with the
required pinned-SDK/output arguments. The compiled profile name stays
balanced-centered and its usb_hybrid field becomes 1; compare that field and
receipt hashes rather than treating an artifact label as a new profile.

An actual production need that remains unmet for 3 ms allows capacity refill for
250 ms, once per need episode. The window does not enlarge the FIFO and is
cancelled at a source or USB epoch change. This is an experimental response to
producer scheduling delay, not packet-loss repair or a guarantee against a
first unseen interruption. Its latency/control transients and clustered-stall
results must be retained separately from steady-state centered behavior.


## Guarded centered candidates with predecessor dynamics

balanced-v2 and resilient-v2 retain the corresponding centered guarded queue,
fixed ring target, cubic kernel, epoch fence and default prefill. They enable
predecessor P3/I3 controller dynamics and disable the rate observer/feedforward.
These two changes are explicit: comparison with balanced-centered or
resilient-centered is not a single-factor estimator experiment. The direct
linear-v2-control and phase-v2-control controls, and the coupled matrix's
separate controller/feedforward combinations, establish those causal comparisons.

| Candidate | Target / queue minimum | Kernel | Controller / observer |
|---|---|---|---|
| balanced-v2 | 1200 frames / 10 ms | Cubic 1 | Predecessor dynamics / off |
| resilient-v2 | 1440 frames / 20 ms | Cubic 1 | Predecessor dynamics / off |
| fidelity-v2 | 1200 frames / 10 ms | FIR16 3 | Predecessor dynamics / off |

The 40 ms adaptive ceiling, reserve guard, normal phase policy, centered demand,
539-frame initial FIFO prefill and no-concealment accounting are unchanged.
Hybrid refill, compact allocation, runtime metrics and speaker ownership remain
independent off-by-default options. fidelity-v2 differs from balanced-v2 only
in interpolation; target execution cost remains unmeasured. All three remain
experimental until exact-source native, target-build and physical qualification.

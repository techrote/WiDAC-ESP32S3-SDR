# Renaissance 002: clock and DSP experiments

**Experimental / Draft / HOLD.** The original Q16 and predecessor clock-v2
implementations remain independent references. These additions do not change
wire formats, USB descriptors, HID reports, microphone-prefill defaults, pairing,
or physical acceptance requirements. Firmware profiles select actual algorithms;
a successful build or accounting test does not qualify uninterrupted audio.

## Reproduce the experiments

Requires C11 GCC/Clang (MinGW-w64 GCC on Windows), Python 3.10+, and NumPy for
the optional signal experiment. Install either FFmpeg with its flite filter or
espeak-ng/espeak for synthetic speech. The required-speech flag fails explicitly
if neither generator works.

~~~sh
python experiments/widac/audio-udp/renaissance-lab/dsp_run.py --output new-dsp-core
python experiments/widac/audio-udp/renaissance-lab/dsp_run.py --output new-dsp-san --sanitize
python experiments/widac/audio-udp/renaissance-lab/dsp_run.py --output new-dsp-audio --audio --require-speech --clock-seconds 120
python experiments/widac/audio-udp/renaissance-lab/dsp_run.py --output new-dsp-long --clock-seconds 7200
python experiments/widac/audio-udp/renaissance-lab/dsp_generate_tables.py --verify
~~~

Each output is a **new directory**, not a JSON filename. The runner refuses to
overwrite evidence. It records commands, compiler, platform, Git commit/tree,
source and executable SHA-256, JSONL metrics, and a summary. Its current 96-case
clock population totals 192 virtual hours when each case runs for 7,200 seconds.
Earlier 40-, 64- and 80-case receipts retain their original case counts. Duration
means virtual event time, never physical board streaming.

Native failures retain complete logs and print bounded failure diagnostics.
Partial C receipts are flushed before an assertion can abort. Sanitizer builds
also use `-fno-sanitize-recover=all`, so a UB report must terminate the subprocess.
Earlier checkpoint006 sanitizer receipts enabled instrumentation but did not
explicitly disable recovery; they are preserved as weaker evidence until a fresh
fatal-mode campaign passes. A candidate's
accuracy goal can fail while the remaining population executes. Such failures
appear under `candidate_selection_failures` and
`REJECTED_CANDIDATES_PRESENT`; execution/accounting PASS does not erase them.

## Implemented interpolation alternatives

| Kernel | Numerical design | Support and storage |
|---|---|---|
| Rounded linear | Q32 fraction; symmetric nearest rounding | Two input samples; no coefficient table |
| Cubic | Catmull–Rom polynomial in Q20; saturating output | One past and two future samples |
| FIR8 | Normalized Lanczos-4; 65 phase rows; Q30 coefficients; interpolation between rows | Three past and four future samples; 2,080 table bytes |
| FIR16 | Normalized Lanczos-8; same phase representation | Seven past and eight future samples; 4,160 additional table bytes |

Both FIR tables together occupy 6,240 read-only bytes. The adaptive reader's
history grows by 16 bytes for FIR16 support, and its maximum local sample window
is 64 bytes. Actual host ABI state sizes are printed; target map/size reports
remain the authority for SRAM and flash layout. FIR16 adds four lookahead frames
relative to FIR8, 0.083 ms at 48 kHz. It does not add a whole packet.

These are near-unity fractional-delay interpolators, not arbitrary-ratio
downsampling anti-alias filters. Cubic and FIR kernels can overshoot full-scale
PCM; saturation is counted. ESP32-S3 timing, flash/cache behavior and lock time
are unmeasured until the owner executes the optional timing profile. No SIMD or
ESP-DSP speedup is claimed.

The coefficient generator verifies exact stored coefficients, DC normalization
and a little-endian signed-int32 SHA-256. Formula tests independently evaluate
double-precision linear, cubic and normalized sinc expressions. The current
population checks 240,000 samples per kernel, including all 65,536 full-scale
16-tap corner sign patterns, DC, impulses and varied PCM. Maximum allowed formula
disagreement is 0.7 LSB for linear/cubic and 12 LSB for either compact FIR table.
This gate measures implementation agreement with its formula, not transparency.

The actual ring reader has its own all-sample reference, including Q32 phase,
past-sample history, ring wrap and changing rate correction. No kernel is judged
only by an isolated function call.

## Clock domains and the new observer alternatives

Accepted packet source-frame frontiers are compared with cumulative frames
requested by actual microphone callbacks. Sampling occurs before the jitter
queue. Changing packet reserve therefore does not directly move the observer's
clock axis. Source/receiver timestamps gate reordered inputs, jumps and long
interruptions; their absolute times need not be synchronized.

This measures the **packet-produced stream against receiver callback demand**.
It does not independently recover the source host USB clock before TX ASRC, or
count audio delivered by the host. The complete timing chain retains both rate
conversions and the USB service policy.

| Observer | Window / filter | Purpose and limitation |
|---|---|---|
| STABLE, value 0 | 32 half-second bins; 16-bin minimum; integer 1/16 smoothing | Original new-observer reference; integer smoothing has a small deadband |
| STABLE_Q16, value 1 | Same bins/window; fractional Q16 smoothing | Isolates filter quantization without changing the time window |
| TRACKING, value 2 | 16 half-second bins; 8-bin minimum; fractional 1/4 smoothing | Faster varying-rate response; adverse callback-staircase aliasing is retained |
| Phase-assisted API | Either observer profile with timestamp-assisted fractional callback coordinate | Addresses staircase quantization; independent opt-in architecture |

The phase-assisted API takes one coherent tuple: callback demand frontier,
timestamp of that demand event, and generation. The event timestamp must use
the same local monotonic clock as packet arrival. A bounded us/frame observer
learns from successive tuples, projects at most 20 ms beyond the last event,
and requires three plausible intervals. Implausible callback intervals and
stale demand invalidate the estimate. A small backward projection caused by
callback jitter is held at the previous coordinate and counted.

**Projected frames are a regression coordinate only.** They must never enter
delivered-frame, packet-loss, starvation or concealment counters. Timestamp
assistance does not turn a callback demand into successful USB delivery.

The source session and capture epoch invalidate the observer. The coarse path
also invalidates a stopped output frontier after 100 ms. Reordered/duplicate
source frontiers cannot overwrite a newer observation. Degenerate windows
invalidate old estimates. The observer is RX-task-owned; publish only a coherent
ppm/valid/generation snapshot to the audio callback. Regression runs outside
audio spinlocks.

## Occupancy control and its interaction with transport

The adaptive reader retains a fixed pre-read PCM target, time-normalized
250 ms occupancy smoothing, anti-windup, ±2,000 ppm authority and correction
slew near 800 ppm/s. Feedforward is bounded to ±1,800 ppm. A valid/invalid
feedforward transition compensates the integral, within its bound, to avoid
double-applying a rate estimate.

The optional gentle phase servo reduces occupancy gains only when an observer
is valid: proportional 0.5 versus 3 ppm/frame, integral 0.125 versus 1
ppm/frame/second. It tests whether packet-sized occupancy variation should
have less authority once an independent rate estimate is available. Gain
transitions compensate the integral; it is not a renamed preset.

A separate `widac_adaptive_asrc_set_v2_control` option reproduces predecessor
P3/I3 gains and immediate bounded correction. With feedforward disabled and a
fixed target, a 5,000-callback fixture requires identical controller state,
Q32 phase, frame consumption and underflow to the actual predecessor function.
Rounded interpolation can differ in PCM value; bit identity is not that gate.
The clock population isolates this reference dynamics with and without the
phase-assisted observer, at the same 1,200-frame target. This addresses a
concrete v3 difference: I1 and the extra slew may reduce disturbance response.

The packet controller owns packet reserve. The ASRC owns the PCM-ring target.
Transport disturbance freezes integral growth. Explicitly changing the PCM
target resets its error filter/integral; it must not be interpreted as clock
drift. The integrated fixture separately evaluates USB demand, packet reserve,
rate control and callback timing. Direct-ring results cannot prove those loops
cooperate in firmware.

The direct-ring clock population compares original, clock-v2, occupancy-only
adaptive PI/slew, original observer+PI, Q16 observer+PI, tracking+PI,
tracking+gentle servo, phase-assisted tracking+PI, and phase-assisted
tracking+gentle servo, v2 dynamics with rounded linear, and phase-assisted v2
dynamics. All new controller comparisons use the same 1,200-frame
target. Four additional target pairs compare clock-v2 and the original observer
at 720, 960, 1,440 and 2,400 frames.

Inputs include ±200 ppm relationships, asymmetric +900/−300, −900/+300 and
+1200/−300 ppm, different source/sink sinusoidal drift, recovered ordered
0–3 ms jitter plus 10 ms every 137 packets, ordered 30 ms stalls, and repeated
15-second capture resets. Reports retain frame conservation, hard zeros,
priming, rejected input, occupancy distributions, correction distributions,
observer error, first supported output and latency-related timing.

## Recovery alternatives and exact accounting

The recovery engine has 32-frame stereo history, a common residual-gated AR(2)
coefficient, amplitude bounds, at most 240 continuation frames, and bounded
return fades. No allocation or floating-point calculation occurs in streaming.

| Mode | Behavior |
|---|---|
| AR2, value 0 | Original residual gate, held fallback, five-ms decay and constant-origin return fade |
| HOLD, value 1 | Explicit held-sample decay comparator |
| GUARDED, value 2 | Stronger residual and half-window stationarity checks; bounded sample step; predicted-waveform return for trusted short gaps; shorter held fade when resumed audio disagrees |

All modes are selectable without changing missing-data accounting. A generated
continuation is not original sample delivery. The reader returns only
ring-supported outputs, excluding every unavailable output even if concealment
renders sound. Missing outputs and missing source frames are distinct quantities
through ASRC. Priming silence, generated continuation, post-limit hard zeros,
and received frames modified by recovery fades have separate counters.

A ring-supported sample can already be transport-generated PCM. Optional packet
PLC therefore uses a separate recovery state at packet playout, receiving
available=false for a generated gap. Its counters refer to PCM before ring
admission; they are not a host-delivery oracle. Epoch changes reset that state
while preserving the selected recovery mode and lifetime totals.

Auditions contain stereo music-like tones, sweeps, transients, impulses, rapid
frequency switches, and intelligible synthetic speech. Every stimulus uses the
same 1 ms, 5 ms and 30 ms loss windows for zero, original AR2, HOLD and GUARDED.
Each also has all four resampler versions. The speech manifest records generator
version, executable/source hashes and any native-rate conversion. WAV files are
synthetic host artifacts, never physical recordings.

Boundary step alone is not an error oracle: high-frequency source audio can
naturally have large steps. Reports retain the old absolute boundary metric and
add per-gap original-waveform RMSE, generated energy, return-window RMSE and
boundary error relative to the original step. Reduced RMSE or boundary error
does not constitute a listening assessment or recover missing information.

## Evidence already observed and adverse results

The following are measured hosted C results from cumulative
[e8453b12](https://github.com/techrote/WiDAC-ESP32S3-SDR/commit/e8453b12df8483d88244191d0cc8848be39a28b0),
[Linux job 149662460200](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48689946597/job/149662460200).
They precede FIR16, guarded recovery and the new observer alternatives.

| Metric | Linear | Cubic | FIR8 |
|---|---:|---:|---:|
| Formula max error, LSB | 0.5000 | 0.5653 | 10.1988 |
| Host median ns/stereo frame, unsanitized | 3.904 | 6.281 | 14.996 |
| Ideal signal error at 997 Hz, +900 ppm, dB | −56.168 | −85.591 | −57.728 |
| Ideal signal error at 16,001 Hz, +900 ppm, dB | −8.789 | −12.881 | −56.233 |
| Ideal signal error at 20,003 Hz, +900 ppm, dB | −5.391 | −7.076 | −13.308 |

More negative ideal-error dB means less error. Cubic is markedly stronger at
997 Hz; FIR8 is stronger at 16 kHz but loses 1.44 dB at 20,003 Hz and 3.22 dB
at 22,003 Hz. These results motivate an independent FIR16 alternative; they do
not establish one universally transparent or fastest target kernel. Host timing
is not Xtensa timing. The runner separates sanitized timing receipts.

The original recovery reduced the music stimulus's maximum absolute boundary
step from 7,354 to 414 LSB. The sweep worsened from 11,779 to 17,624 LSB. That
adverse result is retained; guarded recovery and waveform-relative metrics
investigate it. Initial speech generation failed because flite was unavailable;
later receipts must show successful generation after the explicit fallback,
rather than assuming package installation suffices.

At unchanged 1,200-frame target in 120-second direct-ring runs:

| Population | Clock-v2 hard-zero frames | Original observer+PI hard-zero frames |
|---|---:|---:|
| +200/−200 ppm, nominal | 0 | 0 |
| −900/+300 ppm with archived jitter | 31 | 57 |
| Different sinusoidal source/sink clocks | 0 | 16 |
| +200/−200 ppm with ordered 30 ms stalls | 2,414 | 3,302 |

The original observer was accurate for several stable-rate populations, yet
the complete occupancy/feedforward controller was not robustly superior to
clock-v2. Buffer increases are not credited as controller improvements.

Checkpoint
[283271d3 / run 48692013405](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48692013405)
retains a failed native test campaign. Its added tracking observer used an
unearned final-error expectation below 200 ppm. Independent arithmetic
reproduction identified callback-staircase aliasing: at 400 ppm truth after
75 seconds the tracking estimate was 38 ppm, while the same-window Q16 stable
estimate was 407 ppm. The exposed Windows rerun at
[e94737cb / job 149676312801](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48693988384/job/149676312801)
confirmed the same 38 ppm result and explicitly rejected that accuracy goal. The original accuracy threshold remains an explicit candidate
selection gate. Timestamp-assisted projection is a different implemented
architecture, not a revised label on that failed candidate.

## Checkpoint 005: qualified alternatives and retained failures

The cumulative e94737cb Linux job
[149676312786](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48693988384/job/149676312786)
completed native execution, audio generation and sanitizer fixtures. The
[34 MB artifact](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48693988384/artifacts/16477753195)
contains complete receipts and synthetic auditions. It predates the full
65,536-corner extension and v2-dynamics comparison; those require later receipts.

FIR16 passed 240,000 isolated formula comparisons (7.91 LSB maximum) and
478,080 actual-reader comparisons (7.56 LSB maximum). Linux median costs were
3.517, 7.108, 15.999 and 26.788 ns/stereo frame for linear, cubic, FIR8 and FIR16;
these are host values. State sizes were 384 bytes ASRC, 696 observer and 256
recovery on that ABI.

| Frequency, +900 ppm | Cubic ideal error dB | FIR8 ideal error dB | FIR16 ideal error dB |
|---|---:|---:|---:|
| 997 Hz | −85.59 | −57.73 | −65.14 |
| 6,001 Hz | −42.09 | −48.43 | −77.26 |
| 12,001 Hz | −21.15 | −44.89 | −62.98 |
| 16,001 Hz | −12.88 | −56.23 | −43.71 |
| 20,003 Hz | −7.08 | −13.31 | −60.12 |
| 22,003 Hz | −4.86 | −7.17 | −13.31 |

FIR16 improves most high-band cases substantially, with +0.0046 dB gain at
20,003 Hz instead of cubic's −3.33 dB. Its 16 kHz result is worse than FIR8,
and its 22 kHz result still has −1.44 dB gain. Kernel selection therefore
remains a quality/target-timing choice, not a universal transparency claim.

Synthetic speech was actually generated by espeak-ng 1.52.0, voice en-gb,
155 words/minute, with source SHA-256
`572adf53ccc80b040c56d223a2e4a2e20c27bf70bd84cf2f305d9e3aea72a095`.
The original 22,050 Hz mono fixture was independently converted to 48 kHz and
copied to stereo before C processing.

Guarded recovery reduced the one-ms sweep return-window RMSE from 6,262 to
979 LSB, and the speech return RMSE from 11,625 to 7,591 LSB. However speech
gap RMSE remained 13,146 LSB versus 8,205 for literal zero, so waveform recovery
was worse than silence under that metric. No mode may count concealment as
delivery or claim perceptual transparency. The three stimuli's actual WAVs and
per-gap errors, including adverse music and rapid-switch cases, are retained.

The phase-assisted observer achieved p95 error at most 1 ppm in both nominal
±200 ppm clock relationships. Under different source/sink sinusoidal drift,
observer p95 improved from 531 to 212 ppm and RMSE from 334.5 to 143.2 ppm.
That did not by itself improve continuity: variable-drift hard zeros were
clock-v2 0, original observer+PI 16 and phase+PI 25 at unchanged target. The
gentle phase servo is rejected for selection: phase+gentle produced 12 hard
zeros even in the nominal −200/+200 case, 740 with adverse jitter and 414
with variable drift. These failures motivate the isolated predecessor-dynamics
comparison; they are not hidden by more buffering.

## Checkpoint 006: isolate the predecessor controller

[Checkpoint 006](https://github.com/techrote/WiDAC-ESP32S3-SDR/commit/94db242f157ff0df08d86eb5f15ea79125a97435)
executes all 13 DSP source/laboratory files, including coefficient regeneration
and the expanded full-scale population. Linux job
[149683512920](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48696096838/job/149683512920)
passed native/audio/sanitizer execution. Windows DSP stages passed; the overall
Windows job separately failed the reverse-adapter fcntl portability fixture.
That unrelated failure is retained and must be corrected before calling the
whole Windows regression successful.

The explicit v2-dynamics fixture passed 5,000 callbacks and 2.4 million stereo
output frames with identical Q32 phase, controller state, consumed counts and
underflow. All eight matched 120-second and 7,200-second v2-dynamics rows also
exactly reproduced the original v2 controller's metrics. New interpolation
therefore need not inherit v3 controller changes.

The [long job](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/48696096838/job/149683512839)
completed 96 cases of 7,200 seconds each, 192 aggregate virtual hours. The raw
structured numerical receipts and exact provenance are preserved in
[dsp_qualification_006.json](dsp_qualification_006.json).

| Two-hour population, fixed 1,200-frame target | v2 hard-zero frames | Phase observer + v2 dynamics |
|---|---:|---:|
| Nominal +200/−200 ppm | 0 | 0 |
| Nominal −200/+200 ppm | 0 | 0 |
| −900/+300 ppm with archived jitter | 31 | 31 |
| Different sinusoidal source/sink clocks | 66 | 88 |
| Ordered 30 ms stalls | 200,728 | 198,030 |
| Repeated 15-second capture resets | 0 | 241 |

Active phase feedforward is **not selected for general continuity**. The new
phase observer remains a useful accurate clock diagnostic and an independently
selectable experiment. V2 dynamics without feedforward is the conservative
controller direction for independently improved interpolation and the qualified
USB/queue policies. Coupled pipeline evidence still determines the final profile.

The same two-hour population with the original v3 dynamics shows why short runs
alone are insufficient: variable-drift hard zeros improve from v2's 66 to 26
with phase+v3, but asymmetric startup, repeated resets and network stalls
regress. No single favorable cell overrides that trade-off.

The expanded numerical maximum errors are linear 0.500 LSB, cubic 0.580,
FIR8 10.328 and FIR16 9.658, within the original/tightened gates. Full-scale
corner saturation is explicitly counted. Both coefficient arrays regenerate
bit-identically on Linux and Windows. Dominant residual FFT bins are recorded
alongside gain and integrated error; they include images/modulation, quantization
and distortion rather than being presented as pure THD.

## Remaining qualification and custody

The execution workspace became unavailable after the initial six C files
compiled strictly. Sources were reconstructed and checkpointed remotely.
Only subsequent hosted receipts qualify reconstructed sources; no lost local
test output is claimed. Source identities and artifacts remain attached to
the experimental Draft PR.

The independent spectral population uses continuous analytic sine/cosine at
exact Q32 coordinates: seven frequencies, two ±900 ppm ratios and four kernels.
It reports gain, stereo quadrature, ideal-signal RMSE, fitted-tone residual and
dominant residual spur. Residual mixes interpolation images/modulation,
quantization and distortion; it is not called pure THD.

Target compilation, actual SRAM, callback/lock time, USB lifecycle behavior,
duplex contention, host latency and unchanged R27/R28 startup/continuity
requirements remain separate gates. New phase/FIR16/guarded alternatives are
unselected until their actual matched receipts support a choice. No hosted
result here authorizes flashing, RF operation, physical acceptance, merge or
release promotion.

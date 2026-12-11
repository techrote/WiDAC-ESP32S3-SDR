# Renaissance 002: clock and DSP experiments

**Experimental / Draft / HOLD.** These sources are opt-in additions. Original
Q16 and predecessor clock-v2 remain separate. They do not change wire version,
USB descriptors, HID report layouts, microphone-prefill defaults, or pairing.
The production firmware adapter selects the actual combinations.

## Reproduction

Requires C11 GCC/Clang (MinGW-w64 GCC on Windows), Python 3.10+, and NumPy for
the optional signal/audition experiment. FFmpeg with its flite filter generates
a synthetic spoken audition when available; absence is recorded explicitly.

From repository root:

~~~sh
python experiments/widac/audio-udp/renaissance-lab/dsp_run.py --output new-dsp-core
python experiments/widac/audio-udp/renaissance-lab/dsp_run.py --output new-dsp-san --sanitize
python experiments/widac/audio-udp/renaissance-lab/dsp_run.py --output new-dsp-audio --audio --clock-seconds 120
python experiments/widac/audio-udp/renaissance-lab/dsp_run.py --output new-dsp-long --clock-seconds 3600
~~~

Each output is a **new directory**, not a JSON filename. The runner refuses to
overwrite prior evidence. It records commands, compiler, platform, source and
executable SHA-256, JSONL metrics, and a summary. The 3,600-second command runs
40 matched cases, totaling 40 virtual hours. Duration controls simulation time,
not a claim that boards streamed for that period.

## Implementations

| Component | Implemented behavior | Bounded resources / limit |
|---|---|---|
| Rounded linear | Q32 phase fraction, symmetric nearest rounding | Two input samples; no table |
| Cubic | Catmull–Rom polynomial in Q20, saturating output | Four samples; one past / two future |
| FIR8 | Eight-tap normalized Lanczos-4 fractional delay, Q30 coefficients, interpolation between 65 phase rows | 2,080 read-only bytes; three past / four future |
| Rate observer | Regression of source minus USB-output frontier against USB-output frontier; 0.5-second averaged bins, 8–16-second span, bounded smoothing | 32 observations; no heap; estimate limited to ±1,800 ppm |
| Adaptive ASRC | Time-normalized smoothed occupancy PI, ±2,000 ppm authority, anti-windup, output slew bounded to about 800 ppm/s | Existing 4,096-frame ring; target is pre-read occupancy |
| Recovery | Stereo-coherent residual-gated AR(2), held-sample fallback, bounded decay, restart fade | 32-frame history; maximum 240 generated continuation frames and 48 modified recovery frames |

The C test prints actual host ABI state sizes; an ESP build's map/size and
callback benchmark remain the target resource authority. No ESP-DSP/SIMD
speedup is claimed. FIR8 is a near-unity fractional-delay interpolator, **not**
an arbitrary-ratio downsampling anti-alias filter.

Cubic and FIR can overshoot full-scale PCM; saturation is counted. This
trade-off remains visible in the numerical full-scale population and the
audio reports. More taps or phase rows would cost memory/CPU; they are not
assumed beneficial without target timing.

## Separate control domains

The source counter is the accepted packet's source-frame frontier. The output
counter is cumulative frames requested by actual USB microphone callbacks.
Packet arrival samples the relationship before the jitter queue: changing
packet queue depth therefore does not directly alter the observer's clock
axis. The sender and receiver timestamps need not be synchronized; their
deltas gate reordered observations, clock jumps and long interruptions.

These are observations of the **packet-produced stream versus receiver
callback demand**. They do not measure the source host's original USB clock
before its TX ASRC. The full timing chain retains both rate conversions.

Source session and capture epochs must invalidate the observer. A stopped
USB output frontier for over 100 ms invalidates it even if the adapter
mistakenly leaves eligibility enabled. Reordered/duplicate source frontiers
cannot overwrite a newer observation. Degenerate windows invalidate old
estimates. A valid/invalid feedforward transition compensates the PI integral
within its anti-windup bound to avoid adding a new estimate twice. Subsequent
rate changes are still bounded by the correction slew; measure their actual
transient rather than assuming immediate convergence.

The packet controller owns packet reserve. The ASRC owns the fixed PCM-ring
target. The caller should freeze integral growth while transport reports a
disturbed state. Changing ring target resets the error filter and integral;
it is an explicit phase-policy change rather than observed clock drift.

## Predeclared comparisons

The C formula oracle uses the independent double-precision linear, cubic and
normalized sinc formulae. It checks 240,000 samples per kernel, including
enumerated full-scale corners, DC, impulses and deterministic varied PCM.
Tolerances are 0.7 LSB for linear/cubic and 12 LSB for the compact interpolated
FIR coefficient table. These measure implementation agreement with each
kernel, not audio transparency or bandlimited reconstruction accuracy.

The independent spectral reference instead samples an analytic continuous
sine/cosine pair at the exact Q32 coordinate. Frequencies are 80, 997, 6001,
12001, 16001, 20003 and 22003 Hz at both ±900 ppm. Report gain, quadrature,
ideal-signal RMSE and fitted-tone residual. The residual includes interpolation
images/modulation, quantization and distortion. Keep high-frequency adverse
results. No universal spectral PASS threshold is used to hide the quality/cost
trade-off.

The clock laboratory uses identical event seeds and input signals for
legacy, clock-v2, adaptive occupancy PI/slew, and rate-observer-plus-PI. It
reports conservation, hard zeros, priming, frame drops, occupancy p50/p95/p99,
correction slew, observer error distribution, and first supported application
output. The initial population includes:

- Source/sink +200/−200 and −200/+200 ppm.
- +900/−300, −900/+300 and +1200/−300 ppm.
- Different source and sink sinusoidal drift periods/amplitudes.
- The recovered ordered 0–3 ms arrival jitter plus another 10 ms every 137 packets.
- Ordered 30 ms stalls every 20 seconds.
- Repeated 15-second capture epoch resets.
- PCM targets 720, 960, 1,440 and 2,400 frames: 5, 10, 20 and 40 ms reserve above one 10 ms callback, with matched clock-v2 controls.

The direct-ring laboratory does not emulate the jitter packet queue or
TinyUSB. The integrated laboratory must measure their interactions separately.
All conservation assertions remain active; adverse hard-zero results are
reported instead of changing the fixture or counting concealment as success.

## Recovery accounting and auditions

Ring underflow is an unavailable **output** frame, which is not generally one
missing source frame through an ASRC. The reader's return value excludes that
frame even if recovery renders nonzero sound. Separate counters record
generated continuation, hard zeros after its limit, and received frames
modified by a recovery fade.

A ring-supported frame may already contain transport-generated PCM. Therefore
the counter is named ring_supported_output_frames; it is never an original
source-delivery oracle. Packet loss, inferred missing coordinates, rejected
packets and resynchronization discards stay in transport counters. Optional
packet PLC uses a separate recovery state at packet playout, receiving
available=false for a generated gap. It must not share callback state.

Auditions include original stereo music-like tones, sweeps, impulses,
transients, and synthetic intelligible speech when flite is available. Each
has a Q32-linear/cubic/FIR comparison and hard-zero versus recovery versions
with explicit 1 ms, 5 ms and 30 ms loss windows. They are generated host WAVs,
not physical recordings. A reduced boundary step is a limited numeric measure,
not a listening assessment or recovery of missing information.

## Custody and remaining qualification

The execution workspace went offline after the initial six C source/header
files compiled strictly. Source was reconstructed from the conversation and
checkpointed on the isolated DSP branch. Reconstructed source supersedes that
earlier compile and requires fresh CI; no lost local test output is claimed.

Target compilation, callback/lock time, static SRAM, USB lifecycle interactions,
full-duplex contention, actual end-to-end latency and R27/R28 physical acceptance
must be evaluated independently. Hosted C execution and synthetic WAVs cannot
establish physical uninterrupted audio. Original physical startup and continuity
requirements are retained.

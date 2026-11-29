# Research directions and the next discriminating measurements

The owner requested exploration across four directions, with video a lower
priority. Bare SDR experiments should first expose the hardware path's limits
without Diviner's display, DSP, radio ownership or ordinary application workload.
Integration cost can then be measured as a separate comparison.

| Direction | Current implementation / observation | Next measurement that would answer the question |
| --- | --- | --- |
| DSP request/result roundtrip | ESP-NOW and other application transports exist in the original mission; raw OOK framing is available. No measured SDR RPC roundtrip. | Small fixed job and result, timestamps on one endpoint for roundtrip, CPU service cost and tail distribution, explicit loss/expiry policy. Compare local compute with communication plus peer compute. |
| Continuous one-way audio/control | The [WiDAC audio-UDP specimen](../experiments/widac/audio-udp/README.md) implements ordinary USB UAC2 playback → local SoftAP/unicast UDP → UAC2 capture, with packet CRC, bounded reorder/concealment and clock servos. R4 TX and R7 RX are physically active. Windows exclusive PCM16 stereo/48 kHz captured a stable 10 s tone with zero packet-sequence faults in the capture window, but one 10 ms receiver startup underflow makes the strict trial FAIL. Sustained R7 idle intervals still show receiver sequence loss (156 missing in one matched 60 s window); exact source/sink HID and host receipts are retained. This Wi-Fi bridge is separate from the finite SDR snapshot audio path. | Compare channel 6 with the build-qualified channel 1 TX profile using paired 60 s idle HID windows, then repeat a sustained exact-endpoint tone capture. Separate startup priming from steady-state underflow without hiding either; retain sender ENOMEM, sink sequence, ring, host continuity and tone-window measurements. Do not claim sustained live audio until packet and audio continuity gates pass. |
| Remote video, lower priority | No video transport, codec or display pipeline has been demonstrated here. | Define image size, scan/update policy and acceptable corruption before choosing an encoder/transport. Finite OOK spectra do not determine video capability. |
| Deliberately imperfect multichannel one-bit audio | Greenfield TDM sigma-delta framing and independent reconstruction models are implemented. Physical custom payload bits and digital reconstructed blocks exist. | Sustain a known continuous source through receiver and reconstruction, characterize channel isolation, noise/distortion versus OSR, interference and erased/corrupt intervals, and actual latency. |

Analog FPV inspires accepting impairment and minimizing buffering. It is not a
claim that these ESP32 probes implement an analog FPV standard, wideband FM video,
or arbitrary continuous IQ transmit. The present transmitter gates a tone using
fields inferred from the exact target's pinned SDK/ROM path. The receiver exposes
finite native IQ capture windows. What can be modulated, recovered and streamed
must be established independently.

The unpaced store loop and received alternating envelope show that the generic
paced benchmark's approximately 1 MHz software limit is not the final RF question.
The frozen isolated paced loop now precomputes timing, preserves source order,
reports achieved rate and overload, and verifies source memory through PHY
startup and execution checkpoints. Its closed physical follow-up supplies finite
independent native captures and known-payload comparisons, including imperfect
4.416 Mbaud reconstruction and initially no matching headers at 8.832 Mbaud.
The later [fan/moving-board repeat](FAN-REPEAT.md) recovers 8.832M headers on
one RX with substantial payload errors; it does not isolate cooling as the cause.
Store rate, envelope periodicity, decoded payload rate and usable audio rate
remain distinct measurements. Continuous capture/playout and an independent
source-to-sink clock reference are the next missing architectural steps.

The 16,380-word RX aperture gives only about 1.024/0.410/0.205 ms at nominal
16/40/80 MS/s. A faster decoder cannot make these snapshots evidence of sustained
streaming. Continuous RX requires an independently verified capture/drain path
and overflow accounting. Likewise, asynchronous host serial arrival times cannot
measure thousands-of-microseconds source-to-sink latency.

Matched hardware, placement and interference controls matter: the stronger
receiver changed after the owner swapped positions. A future board comparison
needs repeated position/orientation swaps and calibrated gain or an explicit
uncalibrated scope. The stronger received code-domain signal reversed after the
swap; position alone has not been causally isolated, and this is not a brand
ranking.

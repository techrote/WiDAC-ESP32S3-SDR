# WiDAC R26 capture-start investigation

**Status: investigation in progress; Draft/HOLD.** R26 demonstrated long steady-state captures with clean host and UDP counters, but its capture-start audio did not pass every repeated start. R27 is a controlled firmware experiment, not a qualified replacement.

## R26 observations

The 20-cycle lifecycle series held the channel-13 Source render session open and started/stopped exclusive 48 kHz stereo PCM16 capture 20 times, for 10 seconds per cycle. The requested WASAPI buffer was 40 ms. Fifteen cycles passed the declared startup check and five failed. All 20 captured 481,920 frames, had zero WASAPI position gaps or overlaps and zero reported host service, discontinuity, timestamp, buffer, or event-timeout faults. All passed the separate 100 ms tone analysis. Source transmission and Sink UDP counters were clean. The exact sample oracle was not enabled, so this is not a bit-exact continuity result.

Nineteen of 20 recordings had an exactly silent first 10 ms. Cycle 1 was the distinct receiver-side startup failure: first-read occupancy was 720/960 frames, with 480 prefill-wait frames, 480 session-reset-silence frames, and 480 total USB-underflow frames; hard and steady-state underflow were zero. Cycles 8, 11, and 18 had a silent first slice and an attenuated second slice despite clean receiver startup counters. Cycle 14 began with nonzero audio that did not correlate to the current tone. These four waveform observations are real, but their precise cause is not proven by the available telemetry.

The independent code audit found a strong, testable explanation for the repeated first-slice silence. On capture activation, the pinned UAC component writes half of the microphone endpoint IN software FIFO with zeros. For the current 48 kHz stereo PCM16 profile, half the 4,312-byte FIFO is 2,156 bytes, or approximately 11.23 ms of audio. That is consistent with a silent first 10 ms and occasional attenuation into the next slice. It does not alone explain cycle 14 or prove the cause of each capture-boundary transient. The active prefill implementation is in [`usb_device_uac.c`](../experiments/widac/audio-udp/firmware/components/usb_device_uac/usb_device_uac.c); FIFO sizing is in [`tusb_config_uac.h`](../experiments/widac/audio-udp/firmware/main/tusb_config_uac.h).

A separate 300-second frame-index/CRC run is not a valid exact-sample verdict because both transmitter and receiver resample. Its oracle failure must not be read as Wi-Fi packet loss. Independent evidence is still useful: the host captured 14,401,920 frames with no position gaps/overlaps or host packet faults; the Sink accepted 60,043 datagrams with zero missing, malformed, duplicate, resynchronised, or dropped packets. Firmware report 6 records two post-start ring short-reads: 240 zero frames from 240/480 available, and 107 from 373/480 available, totaling 347 hard-underflow frames. These are firmware-generated output zeros. The 500 ms feature-report interval bounds when the counters changed, but does not identify whether a brief packet/jitter delay or playout scheduling caused either event. This is separate from the start-time FIFO prefill issue.

## R27 A/B experiment

R27 changes only the UAC microphone FIFO's explicit zero prefill through `CONFIG_UAC_MIC_PREFILL_ON_START=n`. The default remains enabled. Build profile, Kconfig gate, and isolated build configuration are in [`firmware/profiles/r27-no-uac-mic-prefill`](../experiments/widac/audio-udp/firmware/profiles/r27-no-uac-mic-prefill/sdkconfig.defaults), [`Kconfig.uac`](../experiments/widac/audio-udp/firmware/components/usb_device_uac/Kconfig.uac), and [`build.ps1`](../experiments/widac/audio-udp/firmware/build.ps1).

The first R27 image built with ESP-IDF 5.5.6 and had microphone prefill disabled, but its diagnostic network tag did not match the running Source. It was app-only installed and readback-verified on Sharpie; its UAC endpoints returned after reset. The audio trial was not run. The first-attempt receipt and configuration mismatch are preserved in [`initial-attempt-assessment.json`](../evidence/widac-audio-udp/physical/r27-install-sharpie-no-uac-mic-prefill-20261201/initial-attempt-assessment.json).

The corrected R27 image keeps `CONFIG_UAC_MIC_PREFILL_ON_START=n` and uses the Source-matching `R18-CH13` network tag. It built with ESP-IDF 5.5.6, is 803,728 bytes, and has SHA-256 `846b15561cf6436727199f25613ffd76855e13c3f1247a06c95016e1bb46f1cb`. It has **not yet been installed or physically qualified**.

Keep the source board and host setup unchanged. After app-only installation and readback on the Sink, repeat the same 20 × 10 s lifecycle series with the same persistent 997 Hz / 0.1 peak source, exclusive PCM16 stereo at 48 kHz, 40 ms buffer request, endpoint selection, and unmodified startup thresholds. Record raw WAVs and R26/R27 firmware hashes. Compare the first three 10 ms slices and firmware startup/underflow counters per cycle, alongside the existing host and UDP counters.

- **PASS for the prefill hypothesis:** no more than 2 of 20 first 10 ms slices are exactly silent (R26 baseline: 19/20), all cycles meet the unchanged first-20-ms startup policy, and no new hard/steady underflow, USB/host discontinuity, FIFO starvation, or UDP loss appears. The experiment still does not establish ASRC bit identity.
- **FAIL:** more than 2 of 20 first slices are exactly silent, any capture fails the unchanged startup policy for a reproducible firmware/USB reason, or disabling prefill creates FIFO starvation, dropouts, host faults, or steady-state underflow.
- **INCONCLUSIVE:** endpoint/firmware identity is uncertain, a capture is truncated, required diagnostics are missing or gapped, or the two runs differ in another material setup parameter.

Do not relax the first-window threshold after seeing R27 results. If R27 confirms the startup cause, separately qualify the no-prefill profile under repeated and sustained capture before considering it a new default. Investigate the 347-frame steady-state ring-underflow issue with per-event ring/ASRC/jitter/playout snapshots; the existing half-second HID snapshots are too coarse to attribute its cause.

## Evidence

- [R26 20-cycle machine-readable summary](../evidence/widac-audio-udp/physical/r26-capture-lifecycle-20x10s-20261201/series-summary.json)
- [R26 lifecycle archive receipt](../evidence/widac-audio-udp/physical/r26-capture-lifecycle-20x10s-20261201/archive-receipt.json)
- [20-cycle raw evidence archive](https://github.com/techrote/WiDAC-ESP32S3-SDR/releases/download/untagged-2b035b939684a7e5efe6/r26-capture-lifecycle-20x10s-20261201-trial-evidence.zip), SHA-256 `5e2b6794b6485240ec093374f2580738f02e45271261d868409ada9857103d25`
- [R26 300-second sequence trial receipt](../evidence/widac-audio-udp/physical/r26-matched-ch13-sequence-300s-repeat-20261201/trial-receipt.json)
- [ASRC sequence-oracle applicability assessment](../evidence/widac-audio-udp/physical/r26-matched-ch13-sequence-300s-repeat-20261201/asrc-sequence-assessment.json)
- [300-second raw evidence archive](https://github.com/techrote/WiDAC-ESP32S3-SDR/releases/download/untagged-2b035b939684a7e5efe6/r26-r18ch13-sequence-300s-20261201-trial-evidence.zip), SHA-256 `03ca7e110a09bdcf85aca8fe87069879fc1ca3c428c9d07830091b2c142cca95`
- [R26 findings and broader WiDAC status](../experiments/widac/audio-udp/README.md)

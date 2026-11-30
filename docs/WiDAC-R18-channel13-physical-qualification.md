# WiDAC R18 Channel 13 Physical Qualification

**Status: IN PROGRESS — two matched 10-second R21 trials pass; the first five-minute trial passes and the second fails on two in-stream missing UDP packets with a coincident short audio dip. A third identical five-minute repeat is running. Exact ASRC-aware sample continuity remains unqualified.**

## Build and installation provenance

R18 uses a matched TX/RX build from source revision `4ffb8c0059e3aba9de868427aeefee6249fbd811`, ESP-IDF 5.5.6, and GCC 14.2.0. Both profiles select the GB Wi-Fi country configuration and the isolated `WIDAC-R18-CH13` network tag. TX uses channel 13; RX follows the AP channel.

| Role | Image | SHA-256 | Installed image |
|---|---:|---|---|
| Blankie TX | 798,656 bytes | `a4c738a879a9d669d0a9cb3e21c64d39cc01b3b2ae86069652f73607bccf2b07` | R18 TX, app-only readback verified |
| Sharpie RX | 800,912 bytes | `1a119a93fa3c5855d1943d59e9b2b53e0392d8dd292c53b0985234b0ad57c35f` | R18 RX, app-only readback verified and booted |

Both images passed `esptool image_info`. The checked installers detected ESP32-S3 devices with 4 MiB flash, wrote only the role application at `0x10000`, and verified readback. No bootloader, partition table, or eFuse was written. Sharpie's ROM reset initially left COM23 present; a plain reset then removed COM23 and restored its Sink UAC/HID endpoints, confirming that the installed app booted. The install receipts are in `evidence/widac-audio-udp/physical/r18-install-blankie-tx-20261130/` and `evidence/widac-audio-udp/physical/r18-install-sharpie-rx-20261130/`.

## First channel-13 trial: intentionally mismatched receiver image

The first trial was run after installing R18 TX on Blankie but before replacing Sharpie's R17 RX image. The exact selected Windows endpoints were verified through PnP and their matching HID roles. Playback and capture ran in WASAPI exclusive mode at PCM16 stereo/48 kHz with a 40 ms requested buffer. A 997 Hz, 10%-peak tone played for 20 seconds while the captured stream covered 10 seconds.

**Outcome: FAIL.** Windows captured 481,920 frames with no reported device-position gap or overlap, discontinuity packet, silent-packet flag, buffer error, event timeout, or host service deadline miss. The recording was digital silence (RMS 0). Thus clean host capture continuity did not imply successful wireless audio.

The concurrent device evidence identifies a pairing mismatch:

- R18 TX was an AP on channel 13 with zero associated stations and zero UDP datagrams sent.
- The pre-existing R17 RX reported station mode on channel 12, link down, no AP BSSID, zero joins, and 1,235 leave events since boot.
- R17 RX received zero datagrams and counted 480,000 USB-underflow frames during the bounded capture interval.
- Both diagnostic Feature-report probes and interrupt status streams were readable throughout the trial.

This run does not test a matched R18 pair or establish an RF/audio transport defect in R18. It shows that the R17 receiver was not joined to the isolated R18 channel-13 AP, so no audio datagrams could reach that receiver. The changed country profile and network tag are plausible fixes, but the telemetry does not by itself isolate which R17 configuration difference prevented association.

The complete pseudonymized receipt and compressed audio/diagnostic evidence are preserved in `evidence/widac-audio-udp/physical/r18-channel13-tone-10s-20261130/`. The evidence archive SHA-256 is `52505a01da85f6d2c696934052d905732865686d22775b02cdc58735c242fbfc`. The raw source and capture PCM sidecars were byte-compared with their WAV data chunks before archive creation.

## Matched R18 pair

A 10 s idle-only trial first confirmed the link without opening WASAPI: Blankie sent 2,000 UDP datagrams and Sharpie accepted 2,001, with zero send/receive errors, missing or reordered packets, ring drops, or USB underflow. Both HID streams were complete. The [idle receipt](../evidence/widac-audio-udp/physical/r18-channel13-idle-pair-10s-20261130/paired-idle-receipt.json) and [archive receipt](../evidence/widac-audio-udp/physical/r18-channel13-idle-pair-10s-20261130/archive-receipt.json) bind the observation to both image hashes.

Three matched-pair tone trials then used the same explicit PnP-associated endpoints, WASAPI exclusive PCM16 stereo/48 kHz, a 40 ms host buffer request, and 10%-peak 997 Hz audio. Every Wi-Fi correlation check passed: both roles were up on channel 13, the AP BSSID and station matched, and the IP/UDP tuple was correct. TX send errors and ring drops were zero. The receiver accepted all but one observed packet over the 60 s run. **All three overall trials failed** due to receiver output-buffer underflow and/or the tone continuity gate:

| Run | Audio duration | Captured frames | Firmware counters in bounded stream | Tone result |
|---|---:|---:|---|---|
| Matched short #1 | 10 s | 481,920 | TX 2,020 datagrams; RX 2,021 accepted; 0 missing; 173 USB-underflow frames; 0 ring drops | One attenuated 20 ms window; minimum 250 ms window RMS 1,837 vs 2,309 median |
| Matched short #2 | 10 s | 481,920 | TX 2,020; RX 2,023 accepted; 0 missing; 1,475 USB-underflow frames; 0 ring drops | Four attenuated 20 ms windows; two attenuated 250 ms windows |
| Matched 60 s | 60 s | 2,881,920 | TX 12,020; RX 12,024 accepted; 1 missing; 1,821 USB-underflow frames; 0 ring drops | Four attenuated 20 ms windows; one attenuated 250 ms window |

All three WASAPI captures had zero reported device-position gaps/overlaps, packet discontinuity flags, buffer errors, event timeouts, and host service deadline misses. Thus host frame-position continuity passed, but it does not erase digital audio dips or firmware underflow. The direct recorder's strict identity oracle remains **INCONCLUSIVE** because the double-ASRC path does not preserve raw frame-index/CRC codewords.

The timestamped HID logs localize the underflow in both short trials to the audio capture path, and tone dips coincide with those reports. In the 60 s run, 1,821 underflow frames clustered at stream start and around 4.0 s; a separate single missing UDP packet coincided with the late 51.42 s tone dip. The remaining 60 s steady-state interval had no additional reported underflow or packet loss. The current status cadence is about 100 ms, so HID event timestamps bound rather than precisely timestamp counter changes. The evidence implicates receiver buffer/playout timing and at least one late/lost packet; it does not yet distinguish receiver task scheduling, packet arrival jitter, and USB callback demand.

The 10 s idle archive SHA-256 is `d2ff0d720b8c58c7fc241d32d1a731cf685f36f3596fd637b10307a66f5573d3`. Matched tone archive SHA-256 values are `025f7a0a9f44f9e130ceed9a7652876cfc3fb591818e8098b2177392a224085e` (short #1), `e62ad8776f4de93dd90d044d423a176bb6a4fd3afdedd81cb6a69e3af380673a` (short #2), and `b218ed1e163662538e24d1f6ebdc1f2c0e10af7ecd40cdd5b203f460cf2ec915` (60 s). Each trial folder contains the machine-readable receipt and compressed audio/diagnostic archive.

## R19–R21 receiver startup follow-up

R19/R20 telemetry exposed a qualification-classification defect. In the R20 10 s matched trial, the bounded Sink counter recorded 960 USB-underflow frames, all before the 250 ms steady-state window. Report 6 v1 labeled one 480-frame callback as hard underflow at 34,816 ms and a later 480-frame callback as ASRC prefill at 34,832 ms. At that source revision, `capture_cb` deliberately emitted one zeroed callback while clearing a new Wi-Fi session generation, but recorded it in the hard-underflow bucket. The R20 trial remains **FAIL** under its original verdict. Its [receipt and archived audio/diagnostics](../evidence/widac-audio-udp/physical/r20-r19tag-tone-10s-20261130/) and separate [source-informed classification analysis](../evidence/widac-audio-udp/physical/r20-r19tag-tone-10s-20261130/r20-classification-analysis.json) preserve that distinction.

R21 report 6 v2 separates intentional reset silence from ASRC prefill and hard underflow. Its startup policy is fixed in advance: at most one 480-frame reset-silence callback, estimated from firmware uptime within -100 to +250 ms of WASAPI stream start; up to 960 frames of classified ASRC prefill; zero hard underflow; zero underflow after 250 ms; and exact agreement between the classified sum and the independent receiver underflow counter. A late or repeated reset, inconsistent counter, or other underflow fails. Raw counters and the standalone strict recorder verdict remain visible.

The clean R21 RX firmware was built from source `d2c2704beb3ffc39287447d65319700beb8468ca` using ESP-IDF 5.5.6/GCC 14.2.0. Image size is 803,024 bytes; SHA-256 is `fcf1960763c8b5d7f275f15866f12d51d32e48c40952ca48202ba31ece4048ac`. It was installed on Sharpie through COM23 as an application-only write to `0x10000`; the read-only flash-ID check and application readback passed. No bootloader, partition table, or eFuse was written. The build receipt, image validation, and install receipt are preserved under `../evidence/widac-audio-udp/builds/rx-r21-reset-silence-v2-channel13-20261130/` and `../evidence/widac-audio-udp/physical/r21-install-sharpie-rx-report6-v2-20261130/`.

Two 10 s trials used the same matched R18-CH13 transmitter, explicit PnP-associated endpoints, WASAPI exclusive PCM16 stereo/48 kHz, 40 ms requested host buffers, and a 10%-peak 997 Hz tone:

| Trial | Captured frames | RX datagrams | RX underflow | Report 6 classification | Tone / host / Wi-Fi / packet gates | Result |
|---|---:|---:|---:|---|---|---|
| First | 481,920 | 2,022 accepted | 480 | one 480-frame session-reset silence at -19 ms; no prefill or hard underflow | PASS / PASS / PASS / PASS | PASS |
| Repeat | 481,920 | 2,043 accepted | 960 | one 480-frame session-reset silence at -19 ms plus one 480-frame prefill; no hard underflow | PASS / PASS / PASS / PASS | PASS |

Both runs had zero missing/bad/duplicate/reordered packets, ring drops, session-reset counter delta, or post-250 ms USB underflow. The -19 ms event estimate falls inside the predeclared early-skew allowance. The standalone strict capture result remains **INCONCLUSIVE** because no end-to-end sequence oracle is enabled; ASRC makes raw identity codes unsuitable. The [first trial](../evidence/widac-audio-udp/physical/r21-r18tag-tone-10s-20261130/) and [repeat](../evidence/widac-audio-udp/physical/r21-r18tag-tone-10s-repeat2-20261130/) include their compressed archives and structured receipts.

The first five-minute matched R21 trial passed. WASAPI exclusive PCM16 stereo/48 kHz captured 14,401,920 frames in 300.04 s with a 1,920-frame negotiated buffer. Device-position gaps and overlaps, packet discontinuities, silent packets, buffer errors, event timeouts, host service deadline misses, and tone attenuation windows were all zero. Tone median RMS was 2,309.04 PCM units and minimum 250 ms RMS was 2,306.18. The bounded firmware window contained 60,020 TX datagrams and 60,029 accepted RX datagrams, with no packet faults, ring drops, or post-startup underflow. One 480-frame reset-silence event was estimated at -28 ms from stream start and accepted by the predeclared policy; hard and prefill underflow were zero. The [structured receipt](../evidence/widac-audio-udp/physical/r21-r18tag-tone-5m-20261130/trial-receipt.json) preserves the result; the raw audio and diagnostics archive, `r21-r18tag-tone-5m-20261130-trial-evidence.zip`, is attached to the [Draft/HOLD release](https://github.com/techrote/WiDAC-ESP32S3-SDR/releases) (SHA-256 `bb509898a07327fd08e3c0e6558bcff6b34bebf8639ace2d9033bb80f8631f52`). This is one sustained pass, not the three-trial qualification target. The strict identity oracle remains inconclusive.

The second independent five-minute run is **FAIL**, while WASAPI capture itself remains clean: 14,401,920 frames over 300.084 s, no device-position gaps/overlaps, discontinuity, silent packet, buffer error, timeout, or host service deadline miss. Wi-Fi pairing/correlation passed. In the timestamp-bounded firmware window the TX sent 60,020 datagrams with zero send errors, and the Sink accepted 60,032, but its sequence counter recorded two missing packets during active streaming; there were no bad, duplicate, future, stale, or resynchronized packets and no ring drops. Startup classification passed with 480 reset-silence frames plus 480 ASRC prefill frames; hard and post-startup USB underflow were zero.

The two missing-packet counter increment was observed between 15:55:31.247 and 15:55:31.343 UTC. The host analyzer found one 20 ms window at 269.62–269.64 s with RMS 1,642.41 against a median 2,311.51 (ratio 0.710); no 250 ms tone window was attenuated. Mapping that window from the WASAPI stream start places it inside the packet-counter observation interval. Each UDP packet carries 240 frames (5 ms at 48 kHz), so two missing packets could account for 10 ms within the affected 20 ms window; the measured RMS ratio is close to the 0.707 value expected for half a window of full-level tone and half silence. This timing and amplitude agreement strongly suggests a real short audio loss caused by the missing packets, but is not direct sample-by-sample proof. The evidence does not yet distinguish Wi-Fi delivery loss from receiver socket/queue loss. The [structured receipt](../evidence/widac-audio-udp/physical/r21-r18tag-tone-5m-repeat2-20261130/trial-receipt.json), [tone-stream assessment](../evidence/widac-audio-udp/physical/r21-r18tag-tone-5m-repeat2-20261130/tone-stream-assessment.json), and [archive receipt](../evidence/widac-audio-udp/physical/r21-r18tag-tone-5m-repeat2-20261130/archive-receipt.json) preserve this FAIL; the raw archive `r21-r18tag-tone-5m-repeat2-20261130-trial-evidence.zip` is attached to the [Draft/HOLD release](https://github.com/techrote/WiDAC-ESP32S3-SDR). SHA-256: `9b8269ae3ec43f7c4c59186e96ea67af85b7f05b188aad3812e678c041fc2a79`.

## Next measurement

Finish the third five-minute R21 run at unchanged settings to test whether the in-stream packet gap recurs. Count only fully passing runs; the three-trial sustained target is not met. If it passes, exercise stream stop/restart and both board reconnects, then design an ASRC-aware continuity oracle that tolerates interpolation and clock correction while detecting dropped, duplicated, reordered, and corrupted source frames. If packet-loss failure recurs, instrument receive timing, socket queueing, and task scheduling before changing buffering. `WIFI_PS_NONE` is already set in firmware, so a power-save toggle is not a useful first comparison. Preserve full-window startup counters and the host strict verdict; tone detection and clean WASAPI positions are not exact sample continuity.

Channel 13 was selected under the GB profile in software and is subject to the applicable Ofcom IR 2030 conditions.

# ESP32-S3 USB/Wi-Fi Audio Prior Art and Metastudy

**Review date:** 2026-12-01<br>
**Scope:** ESP32-S3 as a native USB audio device, Wi-Fi-attached audio source/sink, or both while doing DSP.<br>
**Disposition:** Architecture is plausible and has precedents; the reviewed external prior art does not qualify sustained USB/Wi-Fi audio. WiDAC has a matched R18-CH13 Source / R26 Sink five-minute tone demonstration with clean steady-state host and UDP continuity, plus one clean five-minute tone window after its startup failure. A separate five-minute full-range sequence trial had zero UDP loss and clean WASAPI positions, but two receiver ring short-reads totaling 347 hard-underflow frames at about 69.5–72.1 s after capture start. A 20-cycle exclusive capture start/stop series produced 15 bounded startup passes and five strict startup failures; all 20 had clean host positions, clean UDP counters, advancing HID diagnostics, and tone present by 100 ms. This demonstrates repeatable usable audio with a measurable first 10–20 ms lifecycle transient; steady-state reliability and exact source-sample continuity remain unqualified. See the [R26 tone receipt](../evidence/widac-audio-udp/physical/r26-matched-ch13-tone-300s-20261201/trial-receipt.json), [five-minute sequence receipt](../evidence/widac-audio-udp/physical/r26-matched-ch13-sequence-300s-repeat-20261201/trial-receipt.json), [ASRC event assessment](../evidence/widac-audio-udp/physical/r26-matched-ch13-sequence-300s-repeat-20261201/asrc-sequence-assessment.json), and [20-cycle lifecycle receipt](../evidence/widac-audio-udp/physical/r26-capture-lifecycle-20x10s-20261201/series-summary.json).

## Executive assessment

The prior art demonstrates the important pieces individually, with one short reported simultaneous USB/Wi-Fi trial:

- Espressif supplies a TinyUSB-based USB Audio Class device component for S2/S3/P4-class targets.
- Community code routes USB UAC playback into an RTP sender at 48 kHz stereo PCM16.
- A board-specific ESP32 USB microphone project sends audio over Wi-Fi and documents a roughly four-second simultaneous USB/Wi-Fi run.
- Espressif publishes high Wi-Fi UDP throughput figures for carefully configured test setups.

None of the reviewed material establishes a reproducible ESP32-S3 system delivering sustained, bidirectional USB audio while concurrently moving audio over Wi-Fi and running representative DSP, with packet integrity, loss, jitter, latency distributions, recovery behavior, exact firmware identity and raw captures. Throughput results and a packetization design are not a substitute for those measurements.

For a 48 kHz stereo PCM16 stream, the audio payload is 192,000 bytes/s (1.536 Mbit/s) in one direction. USB duplex payload is 384,000 bytes/s before framing and control overhead. That is below full-speed USB’s nominal and per-frame transport limits, so the format itself is plausible. This arithmetic does not establish that a particular USB stack, Wi-Fi route, scheduler or receiver can sustain it.

The historical physical R16 pairing is a useful discriminating failure: Windows captured 60.04 seconds with clean capture-position continuity, but the selected sink produced digital silence; source send counters advanced while the R16 receiver counted no UDP datagrams. This points to a fault before the R16 receive counter, but it does not distinguish wrong peer/route, Wi-Fi association, socket binding, receive-task execution or other firmware behavior. It is not evidence that the ESP32-S3 lacks the required capacity.

## Method and evidence grades

This review combines pinned source inspection, vendor documentation, published project claims and the current local physical receipts. Evidence is graded by what it actually supports:

| Grade | Evidence type | What it can establish |
|---|---|---|
| A | Reproducible physical run with pinned firmware, raw capture, sequence oracle and stated criteria | Measured behavior for that board, build, host, configuration and duration |
| B | Physical run or published measurement with partial provenance or limited duration | A demonstrated behavior, with the unmeasured scope called out |
| C | Pinned source/configuration inspection | Implemented design and configured parameters, not field performance |
| D | Vendor documentation or throughput guidance | Supported APIs and design limits/expectations, not application qualification |
| E | Hypothesis or derived arithmetic | A testable explanation or calculation, not an observation |

The search prioritized Espressif primary documentation and pinned upstream sources. It was not an exhaustive search of all commercial products or unpublished implementations. “Not found” below means not found in this bounded review, not proof that no other implementation exists.

## Prior-art findings

### 1. Espressif USB Audio Class device component — Grade D

[Espressif’s `usb_device_uac` guide](https://docs.espressif.com/projects/esp-iot-solution/en/release-v2.0/usb/usb_device/usb_device_uac.html) describes a TinyUSB-based UAC device component and documents S2/S3/P4 targets, stream callbacks, format/channel customization and feedback behavior. It gives implementation guidance for feeding the microphone/capture path on time. The guide’s speaker buffering discussion is specific to the USB OUT / speaker path; it does not guarantee timely data from an application’s capture callback.

Espressif’s [USB-OTG overview](https://docs.espressif.com/projects/esp-iot-solution/en/release-v2.0/usb/usb_overview/usb_otg.html) describes ESP32-S3 full-speed USB and gives an approximate figure of 512 bytes per millisecond. The USB 2.0 specification permits up to 1,023 payload bytes per full-speed isochronous endpoint per frame, with periodic traffic constrained by the frame budget. This 512-versus-1,023 figure is a material implementation-versus-specification difference; neither is an observed WiDAC rate. At 48 kHz stereo PCM16, 192 bytes per millisecond per direction fits either figure at the payload arithmetic level. 96 kHz stereo packed 24-bit is 576 bytes per millisecond per direction, above the Espressif approximation but below the normative endpoint maximum. 192 kHz stereo packed 24-bit is 1,152 bytes per millisecond and exceeds the normative per-endpoint maximum.

The ESP32-S3 uses a shared internal USB PHY for USB-OTG and USB-Serial/JTAG functions. This is relevant to board enumeration and device roles, but does not itself explain an audio-data failure. See the [ESP-IDF USB Host documentation](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/peripherals/usb_host.html).

The guide also documents platform-specific compatibility considerations. In particular, the `CONFIG_UAC_SUPPORT_MACOS` option can affect Windows recognition; compatibility must be established from the actual descriptor/configuration and host enumeration, not inferred from component support alone.

**Assessment:** A credible and appropriate USB building block. It does not provide end-to-end USB+Wi-Fi audio qualification or application-level timing guarantees.

### 2. Espressif Wi-Fi throughput material — Grade D

Espressif’s [ESP32-S3 Wi-Fi performance guide](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/wifi-driver/wifi-performance-and-power-save.html) reports roughly 30 Mbit/s UDP throughput in a lab setup and roughly 88–98 Mbit/s in a shield-box setup, depending on direction and configuration. It also explains tuning factors such as power save and task/core configuration. These throughput results show that the raw 1.536 Mbit/s payload rate is not obviously impossible in favorable conditions.

The measurements do not establish audio packet arrival jitter, tail latency, packet loss under interference, USB callback scheduling, simultaneous USB+Wi-Fi performance, or behavior during DSP. Aggregate throughput cannot answer those questions.

**Assessment:** Useful for configuration and ceiling context. Not an audio acceptance result.

### 3. `netham45/esp32-rtp` — Grade C

At pinned commit [`04562157e92cb8ee92f2c4623ec860e7e7e9ef78`](https://github.com/netham45/esp32-rtp/tree/04562157e92cb8ee92f2c4623ec860e7e7e9ef78), the sender connects USB UAC playback data to a PCM ring and then to an RTP sender. The pinned implementation configures 48 kHz, stereo, 16-bit L16 audio in 1,152-byte packets, corresponding to 288 stereo frames or 6 ms of payload.

This is a concrete design precedent for USB-to-RTP packetization and decoupling the UAC callback from a network sender. The inspected code does not include a sufficiently controlled sustained latency/loss/jitter qualification to claim reliable real-time wireless audio.

**Assessment:** Strong implementation precedent; no high-confidence performance claim.

### 4. `nbonamy/esp32-usb-mic` — Grade B for its short demonstration; Grade C for implementation details

At pinned commit [`a5d283fad4f967d4795702f95666dba479d6a6c0`](https://github.com/nbonamy/esp32-usb-mic/tree/a5d283fad4f967d4795702f95666dba479d6a6c0), the project implements a board-specific USB microphone and Wi-Fi PCM transport. The USB UAC callback reads the analog microphone and submits the same mono block to a nonblocking wireless queue; a separate background microphone task is suppressed while USB callbacks are active to avoid reading the I2S source twice. The README’s main battery-powered wireless runs use USB unplugged. It also reports a short, roughly four-second simultaneous USB+Wi-Fi run: 95,727 of 96,000 USB samples were nonzero, and Wi-Fi transmission returned to roughly 100 packets/s after a handoff underrun.

This is a brief self-reported existence proof that simultaneous operation has been attempted and worked for a short capture. It is not a sustained integrity result, and it does not establish zero-loss delivery, latency distributions or a general S3 capability envelope. The firmware is board-specific and centers on analog microphone capture, unlike WiDAC’s digital USB source/sink objective.

**Assessment:** Do not describe the prior art as having no simultaneous-operation evidence. Describe it accurately as a short, limited demonstration without robust qualification.

### 5. ESP32-Scream receiver and adjacent projects — Grade C/D

[netham45’s ESP32-Scream receiver](https://github.com/netham45/esp32-scream-receiver/tree/9d8f72b588aa71e1d0d2a1ba7222577cfeea5e36) is an older S3 USB sound-card-to-Wi-Fi implementation and is marked deprecated. The [Scream project](https://github.com/duncanthrax/scream) and its receivers provide useful packet sizing and buffering ideas. For example, a 1,152-byte stereo PCM16 packet represents 6 ms at 48 kHz; buffering four such payloads is about 24 ms. That is a design recommendation or configuration, not a Wi-Fi latency measurement. This older work is adjacent, not a current, reproducible S3 USB+Wi-Fi+DSP qualification.

### 6. ESP32-P4 AES67/Ethernet examples — not an S3 Wi-Fi comparator

P4 examples can inform audio packet formats, clocking and AES67 design. The different processor and wired Ethernet link mean their throughput, latency and timing performance cannot be transferred to ESP32-S3 Wi-Fi.

## Metastudy evaluation

| Capability claim | Prior-art evidence | Evaluation |
|---|---|---|
| S3 can enumerate as a native UAC device | Espressif component and community implementation | Supported as an implementation capability; verify each descriptor and host configuration |
| S3 can forward UAC PCM over a network | Pinned RTP sender code and board-specific microphone project | Demonstrated as an architecture; robust performance remains unproven |
| S3 Wi-Fi raw throughput can exceed 1.536 Mbit/s | Espressif lab UDP figures | Plausible in tuned lab conditions; insufficient to predict continuity or tail latency |
| USB + Wi-Fi can run simultaneously | One brief project report, plus WiDAC short physical trials | Exists as a short demonstration; sustained integrity is not established by prior art |
| S3 can do USB + Wi-Fi + meaningful DSP continuously | No reviewed source met the evidence criteria | Open experimental question; must be measured on the actual firmware/board |
| Historical R16/R11 WiDAC pair works end-to-end | R16 physical 60 s receipt: silence, zero R16 UDP receive count | **FAIL** for this tested pairing; cause not isolated |
| Matched R25 R18-CH13 Sink supports repeated capture starts | Ten 10 s captures, persistent R18 Source, clean host positions, post-100 ms tone passes | Usable audio is demonstrated; strict lifecycle **FAIL** due startup exceptions and HID interrupt-IN diagnostic loss; sample continuity **INCONCLUSIVE** |
| Matched R18-CH13/R26 pair supports sustained audio after startup | 300 s exclusive 997 Hz tone, 60,039 accepted Sink datagrams, no steady-window underflow or WASAPI position gaps | Five-minute tone and steady-state continuity **PASS**; full trial **FAIL** because startup produced 480 prefill-wait plus 480 session-reset-silence frames; exact PCM identity **INCONCLUSIVE** |
| R26 HID status/transport diagnostics operate during UAC capture | 3,001 Sink interrupt-IN status reports, no host timeouts/gaps; report-7 stages advanced together 3,137 times with no queue failure | HID delivery and counter ladder demonstrated during one five-minute trial; not yet a multi-start qualification |
| Matched R18-CH13/R26 sequence path has no receiver output gaps | Five-minute run: zero UDP missing/bad/duplicate/resync/drop counts and zero WASAPI position gaps; report 6 found two post-start ring short-reads totaling 347 frames | UDP and host accounting **PASS**; receiver audio-output continuity **FAIL**; ASRC-invalid exact-sample oracle **INCONCLUSIVE** |
| Repeated R26 capture activation is reliable | 20 exclusive 10 s captures while Source playback stayed open | 15/20 pass the declared bounded startup policy; 5/20 **FAIL** first 10–20 ms startup checks, but 20/20 recover to a passing 100 ms tone analysis; all host positions and UDP counters are clean |
| ESP32-S3 is inherently incapable of the WiDAC target | No evidence supports this | Not concluded; the present failure is consistent with a configuration or implementation fault |

### Historical R16/R11 evidence boundary

The local R16/R11 trial receipt and archived capture are authoritative for that historical test:

- [R16 paired-tone receipt](../evidence/widac-audio-udp/physical/r16-paired-tone-60s-20261130/trial-receipt.json)
- [R16 release archive](https://github.com/techrote/WiDAC-ESP32S3-SDR/releases/download/untagged-56262670833693cc8bbb/r16-paired-tone-60s-20261130.zip)
- [R16 app-only receiver package](https://github.com/techrote/WiDAC-ESP32S3-SDR/releases/download/untagged-56262670833693cc8bbb/rx-r16-hid-diagnostics-app-only-20261130.zip)

For the bounded capture interval, WASAPI exclusive PCM16 stereo at 48 kHz retained 2,881,920 frames (60.04 s) without reported host position gaps/overlaps, silent-packet flags, buffer errors, timeouts or service deadline misses. The captured signal was digital silence. The R11 channel-13 source reported 12,020 UDP sends and no send errors; `txPeerAssociated=true` does not identify the actual peer. The selected R16 sink counted zero received/accepted UDP datagrams and 2,868,960 USB-underflow frames. HID interrupt and Feature status reads continued.

The conclusion is limited to: **the selected R16 receiver did not count any UDP datagrams during this test while the host captured silence**. It does not prove whether packets were sent to another station, the channel/BSSID was compatible, the sink socket was bound correctly, the sink receive task was alive, or the USB callback was faulty. Since the receiver counted zero network datagrams, USB callback behavior should be separately tested with a built-in generated pattern before blaming USB.

Earlier R10/R11 five-minute tone runs provide historical positive evidence for older transmitter/receiver combinations: about 60,000 packets accepted and a recognizable 997 Hz output, with clean steady-state windows after a startup interval. Those runs still reported startup/session faults in full-trial verdicts, and their receipts do not bind exact installed app hashes. They do not qualify the R16 image or the current R11/R16 pairing. Treat them as **historical demonstrations**, not a reproducible controlled A/B.

The R16 Feature HID path proves that the selected diagnostic interface was responsive during the trial. It does not establish USB audio continuity or on-wire Wi-Fi delivery.

### Historical report-ID-4 firmware mismatch

A later read-only Windows HID inventory found one Source and two Sink interfaces. The current host probe can read status Feature report ID 3 from the diagnostic Sink, but no current Source or Sink returns a valid Wi-Fi/socket report ID 4. One Sink reports a 57-byte maximum Feature report length, yet a direct report-ID-4 GET fails with `IOException` (`0x80131620`). The maximum-length capability was therefore a false positive: it reflects report ID 3, not proof that report 4 exists. The initial probe also exposed a host verdict defect because overall `PASS` ignored four failed report-ID-4 reads while status report ID 3 succeeded. The corrected utility probes and validates the actual report ID, and requires both Source and Sink report-4 telemetry for a diagnostic trial. See the [sanitized Windows receipt](../evidence/widac-audio-udp/physical/wifi-feature-report4-capability-check-20261130/receipt.json).

At that point the Wi-Fi telemetry firmware had been rebuilt for both roles at clean commit `60df66f365077452d7911fe572ce2c1cee559596`, while the then-enumerated Source/Sink pair still ran older apps without valid report ID 4. The channel-13 TX image was 798,528 bytes (SHA-256 `590852ff9ea3309b9231ec435be1d622e09b1addf41c289ab810febdc5775a6d`); RX was 799,712 bytes (SHA-256 `72081f0ea069f2d1df56f25cbb14bbb7eb51ac76e08ed0a19ae247de796591de`). Both passed pinned-environment `esptool image_info`. The [app-only pair package](../evidence/widac-audio-udp/builds/wifi-report4-channel13-20261130/widac-report4-channel13-app-pair-20261130.zip) has SHA-256 `4829fe3ab99c400bec9af59d05462449d0da684aefc75862d67743e10116d4fc`. This report-ID-4 mismatch was later corrected: the matched R25 pair returns Feature reports 3–6 and correlates on channel 13, as recorded in the [R25 lifecycle receipt](../evidence/widac-audio-udp/physical/r25-r18ch13-persistent-source-10capture-20261130.json). The remaining diagnostic issue is the separate HID interrupt-IN report stream described in the R25 receipt.

## R26 current physical status and next steps

R26 is now running on Sharpie, the pink-marked Sink; Blankie remains on the R18-CH13 Source. Its R26 app was written at `0x10000` only and readback-verified against SHA-256 `a379ef5a85547c00a3e03b20e88e8a7e9d39d2cde38dd976f4c64ad53c1944f9`. Windows returned the Sink endpoints and HID after reset. COM16 and COM27 were not accessed. No bootloader, partition table, or eFuse was written during the R26 installation.

The 300 s exclusive PCM16/48 kHz, 40 ms WASAPI run captured 14,401,920 frames with zero device-position gaps/overlaps, discontinuity/silent packets, timestamp errors, buffer errors, host timeouts, or host service misses. The 997 Hz analysis passed with RMS 2,311.39, tone-to-total ratio 0.999909, and no attenuated windows. During the bounded steady-state window, the Source had no underflows, ring drops, or send errors; the Sink accepted 59,979 datagrams with no missing, bad, duplicate, stale, resynchronised, or dropped packets and zero USB underflow. The full-window Sink counter includes a 480-frame prefill wait and a 480-frame session-reset-silence callback. First-read occupancy was 720/960 frames, but hard-underflow telemetry remained zero. Preserve this as a startup **FAIL** with a steady-state tone **PASS**, not an overall qualification pass. See the [trial receipt](../evidence/widac-audio-udp/physical/r26-matched-ch13-tone-300s-20261201/trial-receipt.json), [archive receipt](../evidence/widac-audio-udp/physical/r26-matched-ch13-tone-300s-20261201/archive-receipt.json), and [trial archive](https://github.com/techrote/WiDAC-ESP32S3-SDR/releases/download/untagged-2b035b939684a7e5efe6/r26-r18ch13-tone-300s-20261201-trial-evidence.zip).

During that run, Windows received 3,001 Sink interrupt-IN HID reports in about 314 s with no timeouts or report-sequence gaps. The report-7 DWC2/TinyUSB/app counter stages each advanced by 3,137, with zero queue failures. These observations demonstrate functioning HID status delivery and aligned diagnostic counters in this run; they do not establish behavior across many independent starts or prove audio continuity.

The first 10 s frame-index/CRC waveform failed its bit-exact oracle, which is inapplicable to this dual-ASRC path because interpolation changes every coded frame. Its large corrupted/missing counts are not packet-loss counts. Report 6 nevertheless observed two hard underflow events totaling 419 frames. A separate five-minute sequence trial again failed the oracle and also recorded two post-start ring underflows totaling 347 frames. The bounded counter intervals put them at 69.533–70.045 s and 71.581–72.097 s after capture start. A report-5 snapshot matched each report-6 observation within 0.025 ms: the first had 240/480 frames available and 496 frames left in the ring; the second had 373/480 available and 261 left. Both snapshots showed eight jitter packets queued and last packet interarrival times of 5.167 ms and 5.010 ms. This telemetry localizes a receiver ring short-read but does not identify why the ring was short. The trial had zero UDP missing/bad datagrams and zero WASAPI device-position gaps, so neither counter set explains the observed output zeros. Its cumulative 51.3 ms maximum packet interarrival is untimestamped and is not a causal finding. See the [10 s sequence receipt](../evidence/widac-audio-udp/physical/r26-matched-ch13-sequence-10s-20261201/trial-receipt.json), [five-minute sequence receipt](../evidence/widac-audio-udp/physical/r26-matched-ch13-sequence-300s-repeat-20261201/trial-receipt.json), [event assessment](../evidence/widac-audio-udp/physical/r26-matched-ch13-sequence-300s-repeat-20261201/asrc-sequence-assessment.json), and [trial archive](https://github.com/techrote/WiDAC-ESP32S3-SDR/releases/download/untagged-2b035b939684a7e5efe6/r26-r18ch13-sequence-300s-20261201-trial-evidence.zip).

The 20-cycle series confirms that repeated Sink capture starts recover quickly but do not pass the strict startup gate on every activation. Cycle 1 had 720/960 frames at first read plus 480 startup underflow frames; the other four strict failures had no report-6 underflow, but the first 10–20 ms did not match the current 997 Hz signal closely enough. Every cycle passed the 100 ms tone analysis, all 20 had 481,920 captured frames and zero WASAPI position gaps/overlaps, and Source/Sink HID and report-7 counters advanced without observed timeouts, sequence gaps, or queue failures. See the [series summary](../evidence/widac-audio-udp/physical/r26-capture-lifecycle-20x10s-20261201/series-summary.json), [archive receipt](../evidence/widac-audio-udp/physical/r26-capture-lifecycle-20x10s-20261201/archive-receipt.json), and [lossless representative evidence archive](https://github.com/techrote/WiDAC-ESP32S3-SDR/releases/download/untagged-2b035b939684a7e5efe6/r26-capture-lifecycle-20x10s-20261201-trial-evidence.zip).

Next, compare the five startup failures with the R26 capture/alt-setting lifecycle and frame-ring implementation before changing buffering. Then repeat a matched five-minute tone run and develop an ASRC-aware correlation oracle for exact continuity. Do not change packet or ASRC buffer sizes based only on the cumulative maximum interarrival.

## Historical R16 troubleshooting plan (preserved)

The following sequence records the earlier R16 investigation plan. The R16 failure remains valid for that tested pair, but these steps are not the current R25 action plan above.

The sequence below resolves the R16 failure before changing channel, buffer size or firmware behavior. Each stage keeps raw signal/capture, timestamped status samples, exact app image hashes and the explicit outcome. Do not promote an earlier short positive to a sustained pass.

### Stage 0 — Freeze exact trial identity

For each device, record build ID, app SHA-256, source revision, role, and app-only installation receipt. For Windows, retain the selected playback/capture endpoint IDs privately in the runner and publish only redacted role mapping; record WASAPI mode, format, period/buffer request and actual negotiated size. Record start/end UTC and counter boundaries. Do not use COM number alone as board identity.

**Pass:** both images and endpoint roles are proven for the same trial.<br>
**Inconclusive:** any image, device role, or test boundary is inferred from a prior session.

### Stage 1 — Reproduce the R16 symptom with a short bounded run

Keep the existing R11 transmitter/R16 receiver and current legal radio configuration unchanged. Run the deterministic 997 Hz source for 10–15 seconds. Capture a host loopback/reference of the source, sink WASAPI capture, source and sink counter snapshots at start/end, and the raw sequence/payload diagnostics if available.

**Pass:** correct endpoints and formats are selected; both firmware images are bound to hashes; the symptom is characterized.<br>
**Fail:** zero sink receive and silent capture recur. This confirms the symptom only.<br>
**Inconclusive:** role, signal, build or counter boundaries cannot be tied to the same interval.

### Stage 2 — Instrument Wi-Fi state and routing before changing it

Add versioned, privacy-safe diagnostics (hash identifiers before publication) for:

- Wi-Fi mode, configured country, primary channel and channel changes.
- AP BSSID and client count, or STA BSSID and peer/AP identity as applicable.
- Join/leave/disconnect events and RSSI where supported.
- Local IP/subnet, socket bind address and port, destination address and port.
- Datagram attempts, successful local `sendto`, error codes, and sink `recvfrom` counts.
- Packet sequence, payload length, session ID and CRC/error classification.
- Sink receive-task heartbeat and time since last received datagram.

First establish exactly what `txPeerAssociated` means in the running source build. It is not a substitute for a peer identity or a matching sink-side observation. Do not force channel 13 or alter radio policy; first read the actual configured country and channel constraints.

**Pass:** both sides show a compatible channel/peer configuration and the source destination equals the intended sink’s receive path.<br>
**Fail:** a peer, channel or destination mismatch is observed. Correct only the identified mismatch, then repeat Stage 1.<br>
**Inconclusive:** only a generic associated/not-associated flag or local `sendto` success is observable.

### Stage 3 — Attribute the first missing packet

Use a small deterministic sequence/CRC probe through the same UDP socket and protocol parser. Observe every boundary:

1. Source audio callback receives nonzero expected samples.
2. Source packetizer produces expected frame sequence and payload signature.
3. Source socket reports local send result for that sequence.
4. If available, AP/router/monitor capture observes that sequence on air.
5. Sink socket `recvfrom` sees the sequence.
6. Sink parser validates session, length, sequence and CRC.
7. Sink FIFO accepts frames and records watermarks/drops.
8. USB IN callback supplies a recognizable, nonzero output block.
9. Selected WASAPI endpoint captures the expected signal.

Interpret the earliest missing boundary rather than attributing the entire failure to “Wi-Fi” or “USB.” Local UDP send success does not prove delivery. A sink `recvfrom` count of zero is distinct from packet rejection after receive.

**Pass:** one probe sequence is traceable through all available boundaries.<br>
**Fail:** a reproducible boundary stops progressing; preserve its logs and isolate that code path.<br>
**Inconclusive:** the instrumented events cannot be related to sequence/session IDs or clocks.

### Stage 4 — Independently prove source and sink USB paths

- On the source, play the deterministic tone/sequence to the explicitly selected USB playback endpoint and record the actual application packet payload energy/signature before Wi-Fi transmission.
- On the sink, use a firmware-generated tone or sequence that bypasses Wi-Fi and capture it through the selected USB recording endpoint.

This separates a host playback/source UAC issue from a sink UAC output issue. Keep levels safe and never enable host monitoring.

**Pass:** source callback data and sink generated USB capture each match their expected signature.<br>
**Fail:** fix the isolated endpoint path before resuming network qualification.

### Stage 5 — Controlled pairing, channel and competing-client experiment

Only after Stage 2/3 telemetry is available, vary one condition at a time:

1. One identified source and one identified sink, no other sink powered/associated.
2. Same pair, reboot each role in a recorded order.
3. Channel 11 versus 13 only if allowed by the device’s configured country/regulatory policy; otherwise test only legal configured channels.
4. Add a second sink to test whether the AP/client limit or fixed addressing selects a different receiver.

Record the actual AP station list, BSSID/channel, IP/port tuple and test image hashes each time. A possible single-client AP or fixed sink IP conflict is a hypothesis until measured; do not alter `max_connection` or channel merely as a guess.

**Pass:** the intended sink receives and accepts the sequence for repeated short trials.<br>
**Fail:** one variable produces a consistent, attributable failure; retain both control and changed-condition artifacts.<br>
**Inconclusive:** board/pair/channel roles or firmware hashes differ between trials.

### Stage 6 — Re-establish functional audio, then sustained qualification

After short-path success, run three independent 10-second tone/sequence trials, followed by 60 seconds and then 300 seconds. Before each run, define the startup window and allowed startup transient. Keep startup and steady-state metrics separate, but retain the full-window record. The current runner's bounded allowance is one WASAPI `DATA_DISCONTINUITY` flag on packet 1 within 100 ms, plus at most one 480-frame firmware callback underflow whose post-250-ms counter delta is zero. Either event is accepted only when frame count, signal/oracle, device positions, timestamps, silence, buffer handling, and host service are otherwise clean. It remains visible beside the raw strict recorder verdict and full-window counters. Repeated loss, loss beyond the declared startup allowance, or any later discontinuity remains a failure. Use sequence numbers and CRCs for loss, duplication, reordering and corruption; analyze 997 Hz output in short windows as a supplemental signal-health measure. Record:

- Source sends/errors/underflows and source callback sample signature.
- Sink packets received/accepted, bad/missing/duplicate/future/stale/resync counts.
- Sink queue occupancy, underflow/overflow/drop counts and USB callback block timing.
- WASAPI frame positions, discontinuity flags, buffers, negotiated period and signal analysis.
- Reconnect and restart result with exact firmware hashes.

**Functional PASS:** selected source signal is nonzero at the selected sink and sequence/session data is valid.<br>
**Steady-state PASS:** after the predeclared startup allowance, no unexplained sequence loss/corruption/reordering, queue drops/underflows, or host gaps occur during the declared steady-state interval. A startup-only event remains visible in the full-window receipt and is not silently discarded.<br>
If a product reliability tolerance is not yet set, report measured loss and call the result a demonstration rather than a product-grade reliability qualification.

### Stage 7 — Add representative DSP only after transport passes

Run one workload at a time: idle/reference generator, simple scalar effect, waveshaper/filter, delay, then instrument synthesis. Keep transport configuration and audio quality fixed. Instrument callback/block execution p50/p95/p99/max, deadline misses, heap/stack margin, queue watermarks and exact sequence loss. Compare with the idle reference under otherwise matched conditions. Do not extrapolate from an isolated DSP microbenchmark.

## Recommended immediate engineering action

The next firmware change should be **diagnostic instrumentation**, not another buffer-size increase or channel switch. Specifically expose the source’s actual AP/peer state and destination tuple, the sink’s channel/IP/socket bind state, receive-task heartbeat and a short sequence/CRC trace. Then run Stage 1 and Stage 3 with one explicitly PnP-mapped sink. This is the shortest path to distinguish:

- source callback or packetizer silence,
- wrong destination or peer association,
- RF/channel/regulatory mismatch,
- sink socket or receive-task failure,
- parser/session rejection,
- sink queue/USB output failure,
- host capture routing failure.

Preserve the historical positive R10/R11 runs and the R16 failure as separate specimens. Do not replace older trial criteria or claim that the latest trial explains earlier gaps.

## References

- [Espressif USB Device UAC guide](https://docs.espressif.com/projects/esp-iot-solution/en/release-v2.0/usb/usb_device/usb_device_uac.html)
- [Espressif ESP32-S3 Wi-Fi performance guide](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/wifi-driver/wifi-performance-and-power-save.html)
- [Espressif USB-OTG overview](https://docs.espressif.com/projects/esp-iot-solution/en/release-v2.0/usb/usb_overview/usb_otg.html)
- [USB 2.0 specification copy](https://bitsavers.trailing-edge.com/components/usb/USB_2.0_2000.pdf)
- [ESP-IDF ESP32-S3 USB Host documentation](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/peripherals/usb_host.html)
- [`netham45/esp32-rtp` pinned sender](https://github.com/netham45/esp32-rtp/blob/04562157e92cb8ee92f2c4623ec860e7e7e9ef78/main/sender/network_out.c)
- [`netham45/esp32-rtp` pinned defaults](https://github.com/netham45/esp32-rtp/blob/04562157e92cb8ee92f2c4623ec860e7e7e9ef78/sdkconfig.defaults)
- [`nbonamy/esp32-usb-mic` pinned README](https://github.com/nbonamy/esp32-usb-mic/blob/a5d283fad4f967d4795702f95666dba479d6a6c0/README.md)
- [Scream project](https://github.com/duncanthrax/scream)

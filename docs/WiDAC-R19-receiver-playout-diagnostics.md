# WiDAC R19 receiver playout diagnostics

**Status: diagnostic firmware build PASS; first R19 image installed and booted; profile-matched reflash pending. No matched R19 tone trial has run yet.** The R18 channel-13 pair streams, but repeated tone trials showed receiver underflow and audible-level dips. R19 adds read-only receiver telemetry to distinguish buffer starvation from lifecycle silence before changing playout parameters.

## Build identity

| Item | Value |
|---|---|
| Source revision | `13335d44a47cb77a653282908175fc414c1921b7` |
| Source tree | clean; SHA-256 `0b14670fbd3289d18e2fe9301f0836b8a8921a11884cdd66f03361a435cad12a` |
| Profile | RX, `R19-CH13-DIAG`, Wi-Fi country `GB` |
| ESP-IDF | 5.5.6, `880a203ae603d08a94d06aa01e0d6761958e5e9e` |
| Toolchain | GCC 14.2.0, `esp-14.2.0_20260121` |
| Image | 802,240 bytes; SHA-256 `751ce1bab897781dd4b073e81f25e3c0e0f0d846be00f4442894a4f29f933738` |
| Application partition | `0x10000`; app-only package |

The initial diagnostic build completed and `esptool image_info` validated its checksum. Its app-only bundle is `../evidence/widac-audio-udp/release-assets-20261130/rx-r19-audio-diagnostics-app-only-20261130.zip`; it used an isolated `R19-CH13-DIAG` Wi-Fi tag and therefore does not join Blankie's installed `R18-CH13` network.

## Matched R19 receiver profile

The initial R19 image was installed and booted, but its different SSID tag was caught before a paired audio test. A second build keeps the same diagnostic code and uses the installed R18 transmitter's `R18-CH13` tag and GB country setting:

| Item | Value |
|---|---|
| Source revision | `644f99f641683e32161d407821758d2b55250cc3` |
| Source tree | clean; SHA-256 `eca29d396d803e7d1cabd2f93bfa8d8b4d2899e362e14ba038afd352a455f2df` |
| Profile | RX, R19 diagnostics, `R18-CH13`, Wi-Fi country `GB` |
| ESP-IDF | 5.5.6, `880a203ae603d08a94d06aa01e0d6761958e5e9e` |
| Image | 802,224 bytes; SHA-256 `079f02548755dd349aa51507d01c3517b7f36a2b1b3a8ea3559eb54281f8e69b` |

This image passed the pinned target build and `esptool image_info`. Its [app-only bundle](../evidence/widac-audio-udp/release-assets-20261130/rx-r19-r18-tag-app-only-20261130.zip) contains the image, receipt, manifest and validation output.

## Telemetry added

HID Feature report ID 5 carries a versioned 56-byte payload. It reports current/minimum/maximum RX ring occupancy, current/minimum/maximum jitter queue depth, USB capture callback last/maximum duration, playout-task last/maximum interval and work duration, UDP packet last/maximum interarrival time, stream-active and ASRC-primed flags, and cumulative underflow totals. For the last output event it reports uptime, ring frames available, callback frame count, missing frame count, and reason:

- `1`: ASRC/ring underflow while reading queued samples.
- `2`: silence emitted while discarding samples after a receive-session reset.
- `0`: no underflow event recorded.

Reason 2 is counted in the existing output-silence counter because those output frames are zero-filled, but it is explicitly separated from ordinary starvation. This avoids treating lifecycle recovery as evidence of a late UDP packet. Underflow timestamps use the device uptime clock; HID sampling bounds when a host observed a change, not its exact host timestamp.

The callback also now counts full-callback silence in the session-reset branch, which was previously missing from `rx_usb_underflow`. ASRC state resets are protected by the same ring lock used by the callback and telemetry snapshot. The report is diagnostic only: it does not prove that USB packets reached the host or identify RF delivery on its own.

## Software checks

- `WiDACHost` Release build: PASS, zero warnings.
- `UsbAudioCapture` Release build: PASS, zero warnings.
- HID report descriptor regression, including Feature ID 5: PASS.
- HID parser self-check, including all report ID 5 fields and invalid framing: PASS.
- Full Windows offline suite: PASS.
- Wi-Fi feature-correlation tests: 9/9 PASS.
- ESP-IDF RX build from the pinned SDK and clean source: PASS.
- ESP image checksum validation: PASS.
- Hosted CI on source commit `39d65f05c2bd1f84c0b4c7a8a23a13ad52a6b0b3`: PASS; Windows host/offline checks, Python evidence tools, and protocol sanitizers all succeeded ([run 46432354499](https://github.com/techrote/WiDAC-ESP32S3-SDR/actions/runs/46432354499)).

The build and offline checks are software evidence only. They do not qualify the firmware physically.

## Install gate

The initial `R19-CH13-DIAG` image was installed on Sharpie over COM23. Read-only checks identified ESP32-S3 revision 0.2 with 4 MiB XMC flash; the app-only write at `0x10000` and readback hash passed. No bootloader, partition table, or eFuse was written. After a manual reset the Sink UAC endpoints returned, confirming the app booted. Its [install receipt](../evidence/widac-audio-udp/physical/r19-install-sharpie-20261130/install-receipt.json) records the write.

The compatible `R18-CH13` image has not yet been installed. Current Windows state shows the UAC Sink endpoints and no COM23, so Sharpie is back in app mode. COM16 and COM27 are reserved by another agent and have not been opened. The earlier [port check receipt](../evidence/widac-audio-udp/physical/r19-install-port-check-20261130/port-check.json) records that earlier inventory; it predates the COM23 install.

Re-enter Sharpie into ROM mode on its available COM port. Install the matched bundle's app with `flash-app.ps1`; the script performs a read-only ESP32-S3/flash-capacity check, writes only the application at `0x10000`, and verifies readback. Then reset Sharpie normally and run a matched R19/R18 10-second tone trial with `-RequireWifiDiagnostics -CaptureAudioDiagnostics`. Compare Feature ID 5 samples, device underflow counters, UDP interarrival/jitter watermarks, the captured tone dips, and host continuity. Preserve the existing R18 defaults until this measurement identifies a causal condition.

Do not classify the feature report or a clean WASAPI position counter as an exact sample-continuity result. The current tone test is a playout-level and continuity screen; exact ASRC-aware frame-sequence qualification remains separate.

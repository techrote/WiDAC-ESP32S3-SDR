# WiDAC R19 receiver playout diagnostics

**Status: firmware build PASS; physical installation NOT-RUN.** The R18 channel-13 pair streams, but repeated tone trials showed receiver underflow and audible-level dips. R19 adds read-only receiver telemetry to distinguish buffer starvation from lifecycle silence before changing playout parameters.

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

The build completed and `esptool image_info` validated its checksum. The app-only bundle is in `../evidence/widac-audio-udp/release-assets-20261130/rx-r19-audio-diagnostics-app-only-20261130.zip`; the machine-readable build receipt and image-info text accompany the image.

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

No R19 write has been made. The post-build Windows inventory showed the WiDAC Sink audio endpoint still present, did not show the previously identified COM23, and listed COM16 and COM27 as ESP32 USB Serial/JTAG ports. The owner stated that another agent is using COM16 and COM27, so neither was opened. The intended Sharpie-to-ROM-port mapping was therefore not established at install time; the sanitized [port check receipt](../evidence/widac-audio-udp/physical/r19-install-port-check-20261130/port-check.json) records this state.

Once Sharpie has an available, unreserved ROM COM port, install with `flash-app.ps1`, using the bundled app image and matching build receipt. The script performs a read-only ESP32-S3/flash-capacity check, writes only the application at `0x10000`, and verifies readback. Then reset Sharpie normally and run a matched R19 TX/RX 10-second tone trial with `-RequireWifiDiagnostics -CaptureAudioDiagnostics`. Compare Feature ID 5 samples, device underflow counters, UDP interarrival/jitter watermarks, the captured tone dips, and host continuity. Preserve the existing R18 defaults until this measurement identifies a causal condition.

Do not classify the feature report or a clean WASAPI position counter as an exact sample-continuity result. The current tone test is a playout-level and continuity screen; exact ASRC-aware frame-sequence qualification remains separate.

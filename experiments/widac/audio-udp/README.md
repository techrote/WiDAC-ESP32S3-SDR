# WiDAC UDP audio bridge

**Draft / HOLD.** This is an independently buildable ESP32-S3 matched-pair specimen for carrying stereo PCM16 playback from a computer, through the first board's standard USB Audio Class endpoint, over a local Wi-Fi link, and into the second board's standard USB recording endpoint. It uses a local SoftAP and does not require a router, analog codec, extra wiring, or the experimental raw-PHY SDR transmitter.

The source profile is an ordinary UAC2 stereo 48 kHz PCM16 device. Its playback callback writes complete frames to a bounded single-producer/single-consumer ring. A 5 ms sender task uses a bounded linear-interpolation sample-rate servo to track USB playback clock drift, then sends 240 frames per UDP datagram. The receiver validates packets, uses an eight-slot sequence-indexed reorder buffer, conceals a declared missing packet with silence, and feeds a 4096-frame SPSC ring. Its USB capture callback uses a second bounded sample-rate servo to track the independent capture clock. Both servos expose current ring occupancy and correction through diagnostic HID.

The diagnostic HID report exposes compact transport counters; audio streaming does not require a host control program. Its USB interface strings identify Source and Sink separately so Windows audio endpoint selection and HID diagnostics can verify each role. The standard UAC descriptor also advertises a microphone endpoint on the source and a speaker endpoint on the sink; those unused directions return silence. The intended path remains source playback to sink recording.

## Packet budget

The datagram consists of a 40-byte little-endian header and 960 bytes of stereo PCM. It carries magic/version, session and sequence identifiers, first sample-frame index, sender monotonic time, format lengths, and a CRC32 over the header fields and payload. The 1000-byte datagram stays below the common 1472-byte IPv4/UDP payload limit for a 1500-byte MTU. At 200 packets/s, PCM payload is 768 kbit/s before IP, UDP, Wi-Fi and link overhead.

The receiver holds up to eight 5 ms packets and primes after three packets. That is 15 ms before audio ring fill; the ring target is another 15 ms. The source sends unicast to the receiver's fixed `192.168.4.2` station address over the private SoftAP subnet. It waits until a station associates before sending, clears queued audio and starts a new session when the peer leaves or rejoins. These are design starting points, not measured end-to-end latency. Packet CRC is error detection, not authentication or encryption.

## Build and host tests

Pinned build inputs are ESP-IDF 5.5.6 commit 880a203ae603d08a94d06aa01e0d6761958e5e9e, usb_device_uac 1.3.2 and TinyUSB 0.19.0~3. Both profiles use separate build roots:

    .\firmware\build.ps1 -IdfRoot C:\Espressif\frameworks\esp-idf-v5.5.6 -IdfToolsRoot C:\Espressif -OutputRoot C:\widac-build\tx -Role tx
    .\firmware\build.ps1 -IdfRoot C:\Espressif\frameworks\esp-idf-v5.5.6 -IdfToolsRoot C:\Espressif -OutputRoot C:\widac-build\rx -Role rx

Build receipts include the role, source revision, SDK revision, image byte length and SHA-256. Build only; no port is opened and no firmware is installed.

Run the portable protocol, reordering, loss-concealment, wraparound, ring and simulated ±200 ppm clock-drift checks from WSL:

    wsl.exe -e bash -lc "cd /mnt/c/cyd-diviner/widac-sdr-record && gcc -std=c11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined experiments/widac/audio-udp/protocol/widac_wire.c experiments/widac/audio-udp/protocol/widac_jitter.c experiments/widac/audio-udp/protocol/widac_frame_ring.c experiments/widac/audio-udp/protocol/test_transport.c -o /tmp/widac-test && /tmp/widac-test"

Build the Windows playback, capture and HID-diagnostic tools:

    dotnet restore --locked-mode
    dotnet build --no-restore -c Release

Run `WiDACHost --list` to inspect active endpoint names and exact IDs. The player requires an explicitly selected active render ID whose name contains `WiDAC UDP Source`; it does not fall back to the default endpoint. `--hid-list` and `--hid-capture` enumerate and retain timestamped device transport counters without publishing the private Windows device path or USB serial. `test_offline.ps1` verifies the indexed-signal oracle, tone analyzer, wrong-frequency/silence/gap rejection, and the recorder's offline verdict tests. The PR #28 direct WASAPI recorder is retained byte-for-byte in `host-capture`; its source commit and file hashes are listed in `host-capture/CAPTURE-SOURCE.md`.

Use the sequence generator and sequence oracle for standalone UAC path checks only. The integrated WiDAC path deliberately resamples to follow the two independent USB clocks, so sample-for-sample frame-index codes are not a valid end-to-end oracle for that profile. After both roles enumerate, run `run_trial.ps1` with the exact source render ID and sink capture ID printed by `WiDACHost --list`. The script uses a 997 Hz, 10% peak signal, captures exclusive PCM16 with strict host-position continuity, retains HID counter streams from both boards, and analyzes the recorded tone for gaps, unexpected level excursions and clipping. It retains the entire capture; tone analysis excludes a fixed initial 100 ms to allow the receiver's capture ring to prime. It never routes the signal to speakers and does not claim bit identity.

    .\run_trial.ps1 -SourceDeviceId '{exact active render ID}' -SinkDeviceId '{exact active capture ID}' -Seconds 30 -BufferMs 40

## Qualification status and limits

- Portable protocol and ring host tests: PASS.
- Target TX/RX builds: PASS against the pinned SDK. The initial receipts remain available as historical records: [TX](../../../evidence/widac-audio-udp/builds/tx.json), [RX](../../../evidence/widac-audio-udp/builds/rx.json), and the [initial Draft/HOLD firmware release](https://github.com/techrote/WiDAC-ESP32S3-SDR/releases/tag/untagged-249a5688a845c6bcf91f). The follow-up at source revision `45ec0162bc5abc1a3e5dc8d69fe25e7092cbd4fe` corrects role-specific UAC/HID strings and starts a clean UDP session when the peer associates or leaves. Its exact receipts are [TX r2](../../../evidence/widac-audio-udp/builds/tx-r2.json) and [RX r2](../../../evidence/widac-audio-udp/builds/rx-r2.json). TX is 792,400 bytes, SHA-256 `e387934cea11ae0d5405cb1aa7d14e832e02d730202a39a24c25e668bd635eb5`; RX is 795,472 bytes, SHA-256 `833e9959a145c76a583a221d3ae6cd08cedf467e82be8b4508fc9386c37810cf`. Both ESP image checksums and validation hashes passed `esptool image_info`.
- Source first-install: app-only write and esptool read-back verification PASS at `0x10000`; read-only inspection confirmed ESP32-S3 revision 0.2, 4 MiB XMC flash, 2 MiB PSRAM, a 1 MiB factory app partition at `0x10000`, and `USB_PHY_SEL=0`. No bootloader, partition table, or eFuse was written.
- Source UAC playback preflight: PASS. Windows exclusive playback accepted PCM16 stereo/48 kHz at a requested 40 ms buffer for 480,000 source frames. Source HID reported 480,384 USB callback frames, zero ring drops, and 161 valid status reports with zero timeouts, malformed reports, or sequence gaps.
- First-image limitations were directly observed: Windows labeled both WiDAC UAC interfaces `Audio control`, and the shared HID interface was named `WiDAC link status`; this prevented the strict role-name trial runner from selecting them. With no receiver installed, a 16 s HID capture also recorded 4,345 source underflow frames, 3,191 UDP send errors and 9 successful send calls. This no-peer result does not qualify the Wi-Fi link. Role-specific strings and station-associated sending/session reset were added for the follow-up image.
- Sink installation, associated Wi-Fi link, source-to-sink capture, end-to-end continuity, reconnect recovery and long-run drift: NOT-RUN.
- The old finite OOK/TDM and IQ snapshot evidence remains separate. This UDP application is ordinary ESP-IDF Wi-Fi and makes no raw SDR, FM-video, continuous-IQ, calibrated latency, or RF bandwidth claim.
- A successful host test or firmware build is not physical continuity qualification.

After build qualification, map a ROM port to the physical board by putting that specific board into ROM download mode. Do not assign roles from COM-number order. For this experiment, the already-installed WiDAC Source was positively associated with Windows USB device `303A:82D0` and its UAC endpoints. The other device's endpoints were associated with `303A:8001`; enter ROM mode on that board to install the Sink role. The checked installer validates the role receipt, image hash/length, ESP32-S3 ROM response, and detected flash capacity, then writes and reads back only the application partition at `0x10000`:

    .\firmware\flash-app.ps1 -Port <source-ROM-COM> -Role tx -BuildRoot C:\cyd-diviner\_build-widac-tx-r2
    .\firmware\flash-app.ps1 -Port <sink-ROM-COM> -Role rx -BuildRoot C:\cyd-diviner\_build-widac-rx-r2

Replace each placeholder with the COM port reported for the specific board that was just placed in ROM mode. No bootloader, partition table, or eFuse writes are part of this procedure. Use the same host source and capture utility for short tones and sequence-coded PCM, then increase test duration. Preserve startup, disconnect, reconnect, buffer and packet failures instead of excluding them after the fact.

The TX board opens a WPA2 SoftAP named `WIDAC-LINK-24`. The RX station uses the fixed local address `192.168.4.2` and receives unicast UDP on port 49000. The development network is local to the pair; do not reuse the sample password for any external network.

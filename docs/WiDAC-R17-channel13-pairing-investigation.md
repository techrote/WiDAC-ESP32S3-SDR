# WiDAC R17 channel-13 pairing investigation

**Disposition: FAIL.** This 10-second trial did not establish audio delivery. The retained recording is digital silence. It did identify a mismatch between the selected Windows Sink endpoint and the station connected to the Source AP.

## Observed result

- Windows exclusive capture retained 481,920 stereo frames. Device-position accounting reported no gaps, buffer errors, discontinuity flags, or service deadline misses.
- The captured 997 Hz tone had RMS 0. The host recording was continuous silence, not successful audio.
- During the bounded 10-second window, the Source counted 2,020 successful UDP sends, zero send errors, and no TX ring or source-underflow faults.
- The selected Sink counted zero received and accepted UDP datagrams and 480,000 USB-underflow frames.
- The Source reported channel 13, one AP client, and destination `192.168.4.2:49000`.
- The selected Sink reported no AP link or BSSID, channel 4 while disconnected, zero join events, and 67 leave events.
- Trial-salted telemetry showed that the Source AP's connected station MAC did not match the selected Sink's station MAC. The Wi-Fi correlation result was FAIL for channel, link, BSSID, and station identity.

Receipt: `evidence/widac-audio-udp/physical/r17-paired-tone-10s-ch13-20261130/trial-receipt.json`. The recording and raw feature streams are retained beside it locally; the receipt carries the recording hash.

## Cause assessment

The strongest direct finding is that the Source was not connected to the selected Sink. The code allowed only one AP client, reused a common SSID and key across old experimental images, and sent to a fixed sink address. A different compatible S3 could occupy that AP slot. The station hash mismatch establishes a different client, but does not identify which physical board it was.

There is a second plausible channel restriction. The TX profile set its regulatory country to GB for channel 13, while the RX profile had no matching country setting. The pinned [ESP-IDF 5.5.6 ESP32-S3 Wi-Fi reference](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32s3/api-reference/network/esp_wifi.html) says the default country is `01` world-safe mode, limited to channels 1–11, and lists GB as supported. It documents `esp_wifi_set_country_code` as the country configuration API. Therefore the disconnected RX might not have been able to scan the channel-13 AP. The R17 counters alone do not separate this from the wrong-client issue.

The clean WASAPI counters rule out the host recorder as the explanation for the silent waveform in this trial. They do not prove RF delivery, and the Source's successful `sendto` count proves only local send acceptance.

## Corrective experiment

Commit `4ffb8c0059e3aba9de868427aeefee6249fbd811` adds an explicit build-time country code and a matched network tag. The tag forms a dedicated SSID, preventing older images with the shared SSID from joining the single-client AP. Both roles must use the same country and tag; channel 13 requires a non-`01` country profile.

The R18 pair was clean-built from that commit with ESP-IDF 5.5.6, country GB, network tag `R18-CH13`, and channel 13 on TX:

- TX: 798,656 bytes, SHA-256 `a4c738a879a9d669d0a9cb3e21c64d39cc01b3b2ae86069652f73607bccf2b07`.
- RX: 800,912 bytes, SHA-256 `1a119a93fa3c5855d1943d59e9b2b53e0392d8dd292c53b0985234b0ad57c35f`.
- Both images passed `esptool image_info` checksum and validation-hash checks. Both compiled SSID strings were verified as `WIDAC-R18-CH13`.

These build results do not establish that either image was installed or that R18 works physically. The next acceptance trial must first show matching Source and Sink station identities, a connected Sink on channel 13, and matching AP BSSID; then require nonzero tone at the Sink. Preserve any failure rather than treating clean host capture or UDP sends as audio success.

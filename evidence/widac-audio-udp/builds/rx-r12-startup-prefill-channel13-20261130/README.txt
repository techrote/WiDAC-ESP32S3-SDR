WiDAC R12 experimental receiver: rolling startup prefill
Target: ESP32-S3
Role: UAC/UDP Sink
ESP-IDF: 5.5.6, revision 880a203ae603d08a94d06aa01e0d6761958e5e9e
Source revision: 1446d999d45980bf6e728d7eab5aa8102e5f4ccc
App image: widac_udp_audio.bin
Image size: 797120 bytes
Image SHA-256: 3c27e6592b1b4ef92b17a2f65ca186f77c19ca336be1a2e3aff11ed507c46475

This candidate keeps a bounded 960-frame receiver prefill while USB capture is inactive and resets ASRC state separately across network and USB stream lifecycles. Build and ring tests pass; physical startup qualification is pending.

Install only the application at flash address 0x10000 with the repository firmware/flash-app.ps1 script. The package does not include or authorize writing a bootloader, partition table, or eFuses.
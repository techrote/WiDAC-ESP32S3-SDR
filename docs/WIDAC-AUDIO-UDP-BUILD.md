# WiDAC S3 UDP audio build and installation record

These receipts identify the two app images built from the same WiDAC source
revision. Both images target ESP32-S3, use the pinned ESP-IDF and component
versions, pass the ESP image validation checks, and fit the existing 1 MiB
application slot. They are separate roles: `tx` is the USB playback source and
Wi-Fi SoftAP; `rx` is the Wi-Fi station and USB recording sink.

| Role | Bytes | SHA-256 | Receipt |
| --- | ---: | --- | --- |
| Source (`tx`) | 792,160 | `8e103d1447013978d296ce3153c53b6d01f0c81cd0f7a030b973579fab3cad2f` | [tx.json](../evidence/widac-audio-udp/builds/tx.json) |
| Sink (`rx`) | 795,488 | `2508227639e47c0a7f51083b1fad8f5615b1ebe00db81f608d6a2bc1aa0dc534` | [rx.json](../evidence/widac-audio-udp/builds/rx.json) |

Both receipts pin source commit `35303489882098e4fca4255c27554f88babf0afe`,
ESP-IDF 5.5.6 commit `880a203ae603d08a94d06aa01e0d6761958e5e9e`, the Xtensa
14.2.0 toolchain, and the component manifest and lockfile hashes. The image
files are generated in external build directories, not duplicated in Git, and
are attached to the [Draft/HOLD firmware release](https://github.com/techrote/WiDAC-ESP32S3-SDR/releases/tag/untagged-249a5688a845c6bcf91f).
Rebuild them with the commands in the
[specimen README](../experiments/widac/audio-udp/README.md), then compare the
new image hash and byte length with the receipts before installation.

The [WiDAC hosted workflow](../.github/workflows/widac-audio-udp.yml) runs the
portable protocol suite under ASan/UBSan and restores/builds the locked Windows
host tools before running the offline negative cases. The physical ESP-IDF
build receipts above remain a separate, locally executed target-build record.

Installation writes only the selected app image to `0x10000`. The bootloader,
partition table and eFuses are not part of this profile's installation step.
Physical installation and source-to-sink streaming remain pending; build and
image validation do not constitute a physical qualification result.

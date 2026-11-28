# Evidence index

This checkout records **30 closed result/report/receipt files** from immutable
Diviner publication commit
[`28aa418c4b809a284cfbd298fe07fd35913ceea9`](https://github.com/techrote/cyd-diviner/commit/28aa418c4b809a284cfbd298fe07fd35913ceea9).
The [snapshot manifest](../provenance/evidence-snapshot.json) pins each copied
file's original path, exact bytes and URL. The latest executed firmware and
122-file source snapshot remain **`e8b4c8a9f5073db86706f9cebbaefb0476549ef6`**.
An evidence publication commit is not a replacement firmware identity.

A separate **12-file fan-repeat/source-qualification record** comes from
publication [`771064d419c4391f8252a31107606f4a801e8186`](https://github.com/techrote/cyd-diviner/commit/771064d419c4391f8252a31107606f4a801e8186),
pinned by [its own manifest](../provenance/fan-evidence-snapshot.json). The earlier
30 files and publication manifest stay unchanged. The source and executed images
remain e8b; the new commit records additional evidence and interpretation.

| Physical record | Local selected result | Canonical original finding |
| --- | --- | --- |
| Initial classic TX / continuous-IQ RX | [CSV](SDR-PROOF.csv) | [SDR proof](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/SDR-PROOF.md), [calibration interpretation](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/SDR-CALIBRATION-INTERPRETATION.md) |
| Initial native RX / no-export / deferred export | [CSV](METAL-RX-SMOKE-WIFI-FINDINGS.csv), [manifest](METAL-RX-SMOKE-WIFI-FINDINGS-manifest.json) | [RX reference](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/METAL-RX-SMOKE-WIFI-FINDINGS.md) |
| Initial generic paced and unpaced TX | [CSV](METAL-RATE-WIFI-FINDINGS.csv), [manifest](METAL-RATE-WIFI-FINDINGS-manifest.json) | [Rate findings](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/METAL-RATE-WIFI-FINDINGS.md) |
| Initial native framed decode | [JSON](METAL-FRAMED-WIFI-FINDINGS.json), [CSV](METAL-FRAMED-WIFI-FINDINGS.csv) | [Framed findings](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/METAL-FRAMED-WIFI-FINDINGS.md) |
| Matched receiver position swap | [JSON](METAL-FRAMED-POSITION-COMPARISON.json), [groups](METAL-FRAMED-POSITION-COMPARISON.csv), [120 windows](METAL-FRAMED-POSITION-COMPARISON-windows.csv) | [Position comparison](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/METAL-FRAMED-POSITION-COMPARISON.md) |
| Closed fast/direct-PHY follow-up | [JSON](METAL-FAST-FINDINGS.json), [CSV](METAL-FAST-FINDINGS.csv), [manifest](METAL-FAST-FINDINGS-MANIFEST.json), [original report bytes](METAL-FAST-FINDINGS.md) | [Fast findings and full link context](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/METAL-FAST-FINDINGS.md) |
| 576 outside-window S3 temperature readings | [CSV](metal-fast-temperatures.csv), [summary](metal-fast-temperatures.json), [manifest](metal-fast-temperatures-manifest.json) | [Temperature scope](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/TEMPERATURE.md) |
| Exact reviewed images / verified installation | [review](metal-fast-image-review.json), [bundle receipt](metal-fast-bundle-receipt.json), [flash receipt](metal-fast-flash-receipt.json) | The original reviewed image hashes and runtime source IDs remain authoritative. |
| Application state at this publication snapshot | [restoration receipt](metal-final-audio-restore-receipt.json) | COM22/COM23 approved audio apps restored and idle; COM13 retains requested TX, idle; this S3 phase left CYD unchanged. A later fan-assisted rerun is outside this snapshot. |
| CI / portable tools / mission gaps | [19-job CI receipt](ci-e8b4c8a.json), [Windows package receipt](windows-package-receipt.json) | [Final coverage audit](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/FINAL-COVERAGE-AUDIT.md), [recommendations](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/RECOMMENDATIONS-DRAFT.md) |
| Later fan/moving-board framed repeat | [JSON](FAN-FRAMED-REPEAT.json), [CSV](FAN-FRAMED-REPEAT.csv), [manifest](FAN-FRAMED-REPEAT-manifest.json), [original report bytes](FAN-FRAMED-REPEAT.md) | [Canonical report](https://github.com/techrote/cyd-diviner/blob/771064d419c4391f8252a31107606f4a801e8186/evidence/FAN-FRAMED-REPEAT.md), [WiDAC summary](../docs/FAN-REPEAT.md) |
| Temperature range qualification | [source note](TEMPERATURE-RANGE-NOTE.md), [structured source record](TEMPERATURE-RANGE-NOTE.json) | Initial10–80 °C request is not a hard ceiling: pinned driver can auto-range and attempts eFuse correction. Retain98.9 °C; external accuracy and actual range/calibration state remain unknown. |
| Idle check / repeat installation / renewed restoration | [partial idle record](FAN-IDLE-CHECK.json), [RX reflash receipt](metal-fan-rx-reflash-receipt.json), [audio restoration](metal-fan-audio-restore-receipt.json) | [Updated temperature ledger](https://github.com/techrote/cyd-diviner/blob/771064d419c4391f8252a31107606f4a801e8186/evidence/TEMPERATURE.md), [updated coverage audit](https://github.com/techrote/cyd-diviner/blob/771064d419c4391f8252a31107606f4a801e8186/evidence/FINAL-COVERAGE-AUDIT.md) |

The copied original fast Markdown is byte-exact. Its relative archive/method
links retain their **Diviner context**, where the linked files exist. Use the
canonical original finding for navigation to omitted artifacts. The snapshot
manifest records each original relative link's resolved pinned URL and Git object;
those references were checked against the publication tree during import.
Original findings manifests likewise name additional outputs not duplicated here.

`tools/verify_record.py` verifies the local imported bytes, owned document links
and original-report link mapping. That checks record integrity; it does not
re-execute a radio measurement or independently verify RF origin.

## Raw and detailed derived archives retained in Diviner

| Archive | Bytes | SHA256 | Receipt / pinned location |
| --- | ---: | --- | --- |
| `PHYSICAL-CAPTURES-SDR.zip` | 4,207,015 | `12a32067cfa50f957e6d691ed7fa62b704c706e8839b19ba205f0ff8e79aeb0c` | [receipt](sdr-archive-receipt.json), [archive](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/PHYSICAL-CAPTURES-SDR.zip) |
| `PHYSICAL-CAPTURES-METAL-INITIAL.zip` | 15,629,993 | `82501b22b566c4e1f2c519bd932c951a093cf24da8856164c242689042917fa6` | [receipt](metal-initial-archive-receipt.json), [archive](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/PHYSICAL-CAPTURES-METAL-INITIAL.zip) |
| `PHYSICAL-CAPTURES-METAL-FAST.zip` | 13,949,797 | `38ab510e0fd0fe1039f5fca01d9c7e7e9f5cc3ba90579f9161aecf8dc4c4b463` | [receipt](metal-fast-archive-receipt.json), [archive](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/PHYSICAL-CAPTURES-METAL-FAST.zip) |
| `DERIVED-ANALYSES-METAL-FAST.zip` | 26,822,910 | `e65fedfac3532f7935a32daf89ee38118a1afcbbd4bb26833e6b6bf60ed05ef2` | [receipt](derived-analyses-metal-fast-receipt.json), [archive](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/DERIVED-ANALYSES-METAL-FAST.zip), [extraction guide](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/DERIVED-ANALYSES-METAL-FAST.md) |
| `PHYSICAL-CAPTURES-METAL-FAN.zip` | 1,146,393 | `4cbc191f89108681fec2678620458e82b494623e457c7cf9dcff2a9e899a582e` | [receipt](metal-fan-archive-receipt.json), [archive](https://github.com/techrote/cyd-diviner/blob/771064d419c4391f8252a31107606f4a801e8186/evidence/PHYSICAL-CAPTURES-METAL-FAN.zip) |
| `DERIVED-ANALYSES-METAL-FAN.zip` | 353,840 | `f41e5db392d0c47849a9f5327f975a8362683b2baa8d0c9ad102444da029c980` | [receipt](derived-analyses-metal-fan-receipt.json), [archive](https://github.com/techrote/cyd-diviner/blob/771064d419c4391f8252a31107606f4a801e8186/evidence/DERIVED-ANALYSES-METAL-FAN.zip), [guide](https://github.com/techrote/cyd-diviner/blob/771064d419c4391f8252a31107606f4a801e8186/evidence/DERIVED-ANALYSES-METAL-FAN.md), [publication ledger](derived-metal-fan-publication-manifest.json) |

The initial metal archive retains ten closed cohorts, including setup failure,
the old WiFi_NULL phase, both receiver positions, the failed 64-byte USB transfer
and exact retained-buffer re-export. Its closure verified 639 files and 1,195
nested hash comparisons. The later raw archive preserves all five separate
fast/direct-PHY captures: 433 files and 826 nested hash comparisons. The separate
derived archive preserves 22 analysis/envelope/demodulation trees, 759 files;
[the publication ledger](derived-metal-fast-publication-manifest.json) retains
their detailed paths/hashes. Unretained repeated snapshots are not extra analyzed
waveforms, and an exact USB re-export is not another RF acquisition.

The [reviewed image/source bundle](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/UNAPPROVED-SDR-METAL-FAST-IMAGES.zip)
is 7,495,006 bytes, SHA256
`a09f10bf95990103f7515998197e65800bb2598fa7406c1ec4c0b01758969d36`.
The historical `UNAPPROVED` filename predates its separate exact-image test
approval; it neither revokes that approval nor grants production promotion.
The [Windows capture package](https://github.com/techrote/cyd-diviner/blob/28aa418c4b809a284cfbd298fe07fd35913ceea9/evidence/WINDOWS-CAPTURE-PACKAGE.zip)
has 326 ZIP members and source pin `29cb8d2faa9449956016011380571d6e497ec45d`;
its later documentation/attribute snapshot does not retag the executed e8b firmware.

No large ZIP, full-flash/NVS backup, private provisioning file or build cache is
duplicated here. Failed/partial historical attempts retain their original status.
The fan repeat's six shared TX windows, twelve receiver bodies and 36 temperature
readings remain a distinct cohort. Its changed RX2 outcome does not rewrite the
earlier no-header finding or isolate thermal causality. Both repositories remain
Draft/HOLD.

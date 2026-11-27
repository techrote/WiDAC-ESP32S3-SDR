# Evidence index

This checkout keeps selected closed structured results and original archive
receipts. Large raw/IQ and image archives remain with the Diviner performance
mission. The [evidence snapshot manifest](../provenance/evidence-snapshot.json)
pins every copied file's exact bytes and origin publication state. An unpublished
origin field is explicitly null; a source-code commit is never substituted for
the publication commit of a later analysis.

| Record | Local selected result | Full original finding |
| --- | --- | --- |
| Initial classic TX / continuous-IQ RX | [CSV](SDR-PROOF.csv) | [SDR-PROOF.md](https://github.com/techrote/cyd-diviner/blob/codex/perf-characterisation-001/evidence/SDR-PROOF.md) and [calibration interpretation](https://github.com/techrote/cyd-diviner/blob/codex/perf-characterisation-001/evidence/SDR-CALIBRATION-INTERPRETATION.md) |
| Native RX / no-export / deferred export | [CSV](METAL-RX-SMOKE-WIFI-FINDINGS.csv), [original manifest](METAL-RX-SMOKE-WIFI-FINDINGS-manifest.json) | [METAL-RX-SMOKE-WIFI-FINDINGS.md](https://github.com/techrote/cyd-diviner/blob/codex/perf-characterisation-001/evidence/METAL-RX-SMOKE-WIFI-FINDINGS.md) |
| Generic paced and unpaced TX | [CSV](METAL-RATE-WIFI-FINDINGS.csv), [original manifest](METAL-RATE-WIFI-FINDINGS-manifest.json) | [METAL-RATE-WIFI-FINDINGS.md](https://github.com/techrote/cyd-diviner/blob/codex/perf-characterisation-001/evidence/METAL-RATE-WIFI-FINDINGS.md) |
| Native framed decode, original positions | [JSON](METAL-FRAMED-WIFI-FINDINGS.json), [CSV](METAL-FRAMED-WIFI-FINDINGS.csv) | [METAL-FRAMED-WIFI-FINDINGS.md](https://github.com/techrote/cyd-diviner/blob/codex/perf-characterisation-001/evidence/METAL-FRAMED-WIFI-FINDINGS.md) |
| Native framed position swap | [JSON](METAL-FRAMED-POSITION-COMPARISON.json), [groups CSV](METAL-FRAMED-POSITION-COMPARISON.csv), [all 120 windows](METAL-FRAMED-POSITION-COMPARISON-windows.csv) | [METAL-FRAMED-POSITION-COMPARISON.md](https://github.com/techrote/cyd-diviner/blob/codex/perf-characterisation-001/evidence/METAL-FRAMED-POSITION-COMPARISON.md) |

The original findings manifests may reference additional outputs that are
deliberately not duplicated here. Preserve their original names and hashes;
`tools/verify_record.py` checks only the exact local copies listed by the WiDAC
snapshot manifest. Verification of a local copy does not re-execute the analysis
or independently verify RF origin.

## Raw archives retained in Diviner

| Archive | Bytes | SHA256 | Receipt / location |
| --- | ---: | --- | --- |
| `PHYSICAL-CAPTURES-SDR.zip` | 4,207,015 | `12a32067cfa50f957e6d691ed7fa62b704c706e8839b19ba205f0ff8e79aeb0c` | [original receipt](sdr-archive-receipt.json), [archive](https://github.com/techrote/cyd-diviner/blob/codex/perf-characterisation-001/evidence/PHYSICAL-CAPTURES-SDR.zip) |
| `PHYSICAL-CAPTURES-METAL-INITIAL.zip` | 15,629,993 | `82501b22b566c4e1f2c519bd932c951a093cf24da8856164c242689042917fa6` | [original receipt](metal-initial-archive-receipt.json), [archive](https://github.com/techrote/cyd-diviner/blob/codex/perf-characterisation-001/evidence/PHYSICAL-CAPTURES-METAL-INITIAL.zip) |

The metal archive contains ten closed cohorts, including incomplete direct-gain
setup, the successful WiFi_NULL reference/rate/framed exposures, both receiver
positions, the failed 64-byte USB transfer and exact saved-buffer re-export.
It excludes later checked/fast firmware phases and offline analysis products.
Its closure verified 639 files and 1,195 nested hash comparisons. Raw archives
are separate from interpreted reports and their manifests.

Historical reports and raw paths can be followed through
[Diviner Draft PR #7](https://github.com/techrote/cyd-diviner/pull/7). Until the
origin publication commit is pinned in the snapshot manifest, the branch links
above are provisional publication locations. Local copies are still frozen by
SHA256; no complete or failed run is relabeled during this recording step.

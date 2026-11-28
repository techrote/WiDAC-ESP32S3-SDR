# SDR lab notebook

This initial record was assembled on 2026-11-27. Entries identify execution
cohorts rather than assigning guessed wall-clock times to earlier experiments.
The authoritative timing, original source identity, serial bytes and per-file
hashes remain in the closed Diviner evidence archives.

| Cohort / decision | What happened | Interpretation / status |
| --- | --- | --- |
| Original greenfield protocol | Independent framing, header CRC8, sigma-delta TDM and bounded host demodulator implemented; no unlicensed transmitter project copied. | Host models and synthetic impairments are explicitly separate from RF. See source `b71b9ccd9b7ce9f8584dfb36dc47b5a42b97794e`; emitter high-baud CLI update `a036c04caca2bcc295e0bd5439579c82fcdc61d3` does not change symbol bytes. |
| Classic TX → S3 continuous IQ | Actual framed OOK acquired, including 23 kbaud stereo 2 kHz/OSR4. | Three repetitions each recovered 15/16 frames with 0/3,840 compared payload errors; missing sequence 0 is separate. Finite synthetic source/digital reconstruction, no live DAC latency. |
| Bare SDR first | Isolated TX and native snapshot RX remove Diviner/UI/DSP from timed paths. | SDK calibration support remains. Native clocks are nominal, not calibrated. No inference of ultimate RF bandwidth from register limits. |
| Initial direct PHY startup failure | Earlier RX hung in calibration before CLI because the owned MAC/BB power domain had not been enabled. | Failure/backtrace retained. Corrected power-domain startup source `3b4161fbcbd6832264019aa3a4fb993a85798857` reached CLI; it does not validate later receive-enable changes. |
| Three-S3 hardware layout | New identical board became TX (owner's COM14, runtime COM13); older boards COM22 and COM23 are independent RX. About 40 cm apart, free air, dangling boards with random cables nearby. | Owner describes COM22 as a different brand from TX/COM23. Antenna orientation/cable geometry were not controlled; this is metadata, not a causal board comparison. |
| RX reference | `metal-dual-rx-smoke-wifi-02`: 18 completed windows and 189 actual snapshots per receiver. | No TX commands. WiFi_NULL path and deferred export costs measured separately; temperatures disabled. |
| Rate sweep | `metal-dual-rate-wifi-01`: 39 strict exposures, then one masked case with incomplete TX result; remaining 14 not run. | Overall FAILED. Strong received alternating envelope through 1 Mbaud and unpaced ~5.72 MHz component; no clean 11 Mbit/s payload claim. |
| Framed native decode | `metal-dual-framed-wifi-01`: 30 completed shared exposures, two receivers. | Host selected headers/configuration and training fit, never payload quality, from fixed trials. Conditional payload BER and PCM reconstruction only. |
| Owner position swap | COM22/COM23 physical positions swapped, TX fixed and boards kept connected. | Alternating code power advantage switched toward COM23; geometry must be controlled before ranking hardware. |
| Swapped framed attempt 1 | Third attempted COM22 USB body lost exactly 64 bytes; separate `metal read` recovered retained body with original CRC `eee3bd48`. | Original failed attempt stays FAILED. Recovery is USB-only export of the same buffer, not another RF acquisition. |
| Swapped framed attempt 2 | `metal-dual-framed-wifi-swapped-02`: 30 completed exposures with settings/upload pairs matched before/after. | Header-bearing windows COM22 18→13/30, COM23 5→16/30; received domains differ, so pooled BER cannot rank boards. |
| New checked source | Snapshot `9ce79786cd826c5eabf375ef301b3320a6b23d1f` includes explicit receive enable and checked deferred TX USB serialization. | Source/host/compile scope only in this record. The old `3b4161` physical receipts cannot validate the new code. |
| 2026-11-28 source freeze | Imported 122 source/support/license files from Diviner `e8b4c8a9f5073db86706f9cebbaefb0476549ef6`, including fast/source-integrity `b33e512` and native demodulation. | Exact Git-object copies. The `7143b8ff…` demodulator matches the earlier physical-IQ analysis tool. At this source-only checkpoint, new firmware execution was NOT RUN; the later follow-up below is separate. |
| Frozen fast/source-integrity host checks | 77 SDR Python tests, 18,325,941 schedule-oracle checks across 41,048 schedules, 105 actual-loop fake scenarios, 982 source-policy checks and 20 output scenarios pass. | Host/math/fake-driver scope only. The word-preserving overload policy, CRC checkpoints and receipt validation now have reproducible implementations; target timing, RF payload and new-image identity require a separate physical cohort. |
| 2026-11-28 approved physical follow-up | The owner-approved updated applications are now running the next hardware campaign under the parent mission. | IN PROGRESS. Closed analyses, exact image receipts and origin publication commit are pending recording here. This status is not a provisional RF or payload performance conclusion. |

## Follow-up evidence awaiting closure and publication

| Record to append | Required provenance / interpretation |
| --- | --- |
| New firmware cohort | Exact reviewed image hashes and verified runtime identities, distinct from the original `3b4161` images. |
| Direct-PHY RX reference | Terminal capture/analysis receipts; nominal horizon, observed completion, no-export and deferred-export scopes kept separate. |
| Fast / generic / unpaced rates | Complete source-integrity, checked-output and applicable fast-clock receipts; achieved software rates separate from independent native envelope observations. |
| Framed payload comparison | Closed native inputs, fixed demodulator/core identities and declared trials; accepted header/frame/bit denominators, cropped boundaries and missing/failed domains retained. |
| Compatibility / controls | Separate target/configuration cohort and terminal status; no conclusions from an active or partial campaign. |
| Temperature | Explicit sensor-enabled/disabled scope and lifecycle status; no inferred Celsius or stress result from absent readings. |

## Record maintenance rule

Append each new execution as a new source/image/configuration cohort. Keep failed
boundaries, transport errors, finite observation horizons and missing data visible.
Do not silently reclassify old failures after a fix, replace old tool hashes with
new ones, or treat a new source build as the binary behind historical results.

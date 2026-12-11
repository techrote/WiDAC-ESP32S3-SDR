# WiDAC Renaissance 002 — local physical handover

**Experimental / Draft / HOLD. No merge or release promotion.** This handover is for the existing authorized local operator. The cloud mission has not opened a COM port, flashed a board, activated RF hardware, or executed a physical audio trial.

## Start with the existing physical investigation

The next physical work remains the corrected R27 no-prefill investigation, followed by the R28 underflow trace. New Renaissance profiles follow those controls. Preserve each original outcome and complete recording, including startup.

| Identity | Exact reference |
|---|---|
| Predecessor source | b25f119bd4fc1626cc2ff668a081d4f9e6422ccf |
| Physical R28 source | 1cb5c3962f6dcf3f1f817ab7b3b82b2b290d748d |
| Active physical branch | codex/widac-s3-audio-udp; do not edit it from this mission |
| Renaissance branch / PR | renaissance/adaptive-wireless-audio-002 / [Draft PR #5](https://github.com/techrote/WiDAC-ESP32S3-SDR/pull/5) |
| Pinned ESP-IDF 5.5.6 | 880a203ae603d08a94d06aa01e0d6761958e5e9e |
| Original R18-CH13 Source app | a4c738a879a9d669d0a9cb3e21c64d39cc01b3b2ae86069652f73607bccf2b07 |
| Corrected R27 Sink app | 846b15561cf6436727199f25613ffd76855e13c3f1247a06c95016e1bb46f1cb; 803,728 bytes |
| HID descriptor invariant | 79 bytes; 6552898b2396a5cad9a6af218c7a7bb9c64d19bd34c7bbc8ec60a605c003531e |

Read each downloaded candidate's SOURCE.txt, widac-profile.json and role build receipt. The receipt binds source commit/tree, actual compiler definitions, SDK/configuration, ELF, application and HID descriptor hashes. A profile label alone is insufficient. The current PR head may contain documentation newer than the compiled specimen; preserve the specimen's recorded commit.

Blankie remains the Source board; Sharpie, marked pink, remains the Sink. Re-identify their current ROM ports and UAC/HID composites using local records. Historical COM22/COM23 assignments are observations, not current device discovery. COM16 and COM27 remain excluded. Leave the separate COM13 SDR transmitter and unrelated CYD devices alone.

Keep existing board-specific authorization and restoration instructions in the local session. This document does not widen them. Capture the current app identity and the intended final state before an authorized installation. Old metal/audio restoration receipts predate WiDAC and are not instructions to overwrite the current pair.

Use only the existing application-only installer at address 0x10000 with readback verification; preserve bootloader, partition table, NVS and eFuses. The installer does not choose a board or establish authorization. Its COM argument must come from the board just identified locally.

## Recover evidence and prepare the tools

The cloud reverified seven available historical archives and reanalysed six original WAVs. See [the byte receipt](docs/widac-renaissance-002/historical-byte-recovery-004.json). Raw R26 five-minute and lifecycle release assets could not be downloaded with the cloud connection's permissions. Their published hashes and receipts remain in [the historical index](evidence/widac-audio-udp/adaptive-wireless-audio-002/historical-assets.json).

If those original ZIPs already exist locally, run the offline recovery tool against their directory. It checks exact indexed filenames, lengths, SHA-256, ZIP CRC and member paths before analysis:

```powershell
python ./experiments/widac/audio-udp/tools/replay_archived_audio.py --scope critical --local-assets C:/WiDAC-original-archives --retain-archives --output C:/WiDAC-evidence/original-replay
```

Use a fresh output directory. An unavailable original is INCONCLUSIVE; never substitute a synthetic WAV for it. Keep the R26 startup FAIL, 15/20 lifecycle passes, 19/20 silent opening slices, and the separate 347-frame hard-underflow observation.

The portable Windows evaluator is an extracted folder containing WiDAC-Evaluate.exe and its entire _internal directory. Launch the EXE for the file-picker interface, or use its CLI. It opens recordings/receipts only; ordinary WiDAC audio does not depend on it. See [EVALUATOR.md](docs/widac-renaissance-002/EVALUATOR.md).

Build the existing Windows render and capture utilities with their locked dependencies if absent:

```powershell
dotnet restore ./experiments/widac/audio-udp/host/WiDACHost.csproj --locked-mode
dotnet build ./experiments/widac/audio-udp/host/WiDACHost.csproj --no-restore -c Release
dotnet restore ./experiments/widac/audio-udp/host-capture/UsbAudioCapture.csproj --locked-mode
dotnet build ./experiments/widac/audio-udp/host-capture/UsbAudioCapture.csproj --no-restore -c Release
dotnet ./experiments/widac/audio-udp/host/bin/Release/net8.0-windows/WiDACHost.dll --list
```

Resolve current endpoint IDs through the existing PnP/HID role checks. Do not reuse the endpoint GUIDs printed in older physical documents.

## Finite campaign and stop conditions

Complete these stages in order. Keep a separate dated directory and specimen manifest for every configuration. A hardware/identity fault stops that affected stage; retain its failure and continue offline analysis. No result is promoted by averaging away a failed startup or dropping an adverse repeat.

| Stage | Finite work | Question and decision |
|---|---|---|
| R27 causal control | Existing R18 Source plus corrected R27 Sink; 20 independent 10 s capture starts, 40 ms requested buffers, 997 Hz/0.1 tone, persistent Source render | Does disabling only the original mic FIFO prefill satisfy the unchanged R27 gate? |
| R28 trace control | Authenticated R28-equivalent normal-prefill image; one 30 s and one 300 s tone run, then one 300 s indexed stimulus with Reports 4–8 | Does Report 8 correctly bracket a hard ring short-read? Sequence PCM is not a sample-loss oracle after ASRC. |
| Matched receiver comparison | Hold the qualified Source/image, geometry, host settings and stimulus fixed. Test R28-equivalent original, clock-v2, balanced-centered, resilient-1200-centered and resilient-centered: two 300 s tone trials each | Compare full-window outcomes, packet/ring/FIFO/host faults and latency components. The candidates remain experimental. |
| Lifecycle comparison | 20 × 10 s capture starts for each receiver configuration retained after the preceding stage; one source restart and one receiver reconnect per retained configuration | Preserve original startup limits and generation checks; inspect stale waveform evidence separately from zeros. |
| Quality and latency | Per retained candidate: 60 s speech, 60 s multitone/stereo material, 60 s transient/sweep material; three independently timed marker observations if the local setup provides a calibrated common clock | Compare spectral error, stereo behaviour, audible seams and measured latency. File cross-correlation alone is not end-to-end latency. |
| Sustained finalist | One 1800 s mixed-material run for the preferred qualified receiver; record full raw data and periodic counters | Establish a finite sustained observation, without extrapolating to indefinite reliability. |
| Optional recovery modes | Only after the clean path: one matched 60 s disturbed trial each for disabled, AR2, hold and guarded packet recovery | Missing input remains missing even if generated audio sounds smoother. Compare source-relative error and listening, not only maximum edge size. |
| Optional bidirectional candidate | Install the separately identified duplex Source and Sink apps under the existing local authorization. One 30 s and one 300 s simultaneous four-endpoint trial, plus one 10 s endpoint interruption | Establish actual concurrent traffic, both capture windows, contention, queue/lock pressure and recovery. Independent one-way passes are insufficient. |
| Final state | Restore or retain the exact applications specified by the existing local instruction; verify the resulting identities and idle state | Record the final state. Do not infer it from a pre-WiDAC restoration receipt. |

Normal Windows use is a separate usability check: select the WiDAC endpoints in ordinary applications with the custom evaluator closed. Record endpoint enumeration, stereo 48 kHz operation, mute/volume behaviour, opening/closing and reconnect. No proprietary audio driver or mandatory control application is introduced.

## R27 and R28 acceptance stays unchanged

The corrected R27 image was not recorded as physically installed/tested in the authenticated source. An earlier 803,744-byte R27 image, SHA 115c33f8fe08e962c5efc47031f7cfa433760733b966fbdcc78bf235a8e593ac, used the wrong network tag; it is not the specimen for this test.

Follow [the R27 qualification](docs/WiDAC-R27-no-prefill-qualification.md): at most 2 of 20 first captured 10 ms slices may be exactly silent, every cycle must pass the existing first 20 ms startup policy, and no new hard/steady underflow, FIFO starvation, host/USB discontinuity or UDP loss is allowed. Retain the raw first-window analysis, each original cycle result and aggregate result separately. A passing 100 ms-trimmed tone analysis cannot replace the full-window verdict.

For R28, use [the Report 8 contract](docs/WiDAC-R28-underflow-trace-report-8.md). The two newest events are near-event ring/ASRC/jitter snapshots; separate locks make them intentionally non-atomic. Ages and low-bit counters saturate/wrap as documented. Feature retrieval does not prove audio delivery. An empty Report 8 is expected only from a Source image that implements that report; the older R18 Source may not expose it.

The delivery also includes original-rx-no-prefill-control: a newly compiled original-RX image with only the existing R27 Kconfig prefill overlay. It is a controlled comparison against the same-source original-RX image, not the historical corrected R27 binary or a replacement for its authorized investigation. Its profile manifest is identical to original; its generated sdkconfig must differ only in UAC_MIC_PREFILL_ON_START. All ordinary images retain prefill enabled.

The local dirty-tree R28 hashes printed in that older document are distinct from clean hosted artifacts. Use the authenticated clean image receipt for the actual specimen and retain the dirty-tree history as historical evidence.

The declared new ring target changes the minimum first-read occupancy check only. The original bounded 960-frame prefill allowance (at most two prefill events) and one 480-frame session-reset allowance remain unchanged. Cross-report timing near the provisional 20 ms HID boundary remains INCONCLUSIVE until local timestamp skew is calibrated.

## Concrete matched trial commands

These variables must contain current locally verified values. The script checks the selected endpoints against physical HID roles; supplied hashes do not read firmware identity from a board.

```powershell
$cycleArgs = @{
    SourceDeviceId = $SourceRenderEndpoint
    SinkDeviceId = $SinkCaptureEndpoint
    SourceFirmwareSha256 = $VerifiedSourceImageSha256
    SinkFirmwareSha256 = $VerifiedSinkImageSha256
    EvidenceRoot = $NewEvidenceDirectory
    Cycles = 20
    Seconds = 10
    BufferMs = 40
    ToneFrequency = 997
    ExpectedTargetFrames = 960
    CaptureUsbTransportDiagnostics = $true
}
& ./experiments/widac/audio-udp/host/run_capture_lifecycle_series.ps1 @cycleArgs
```

Use target 960 for R27/R28-equivalent original, 1200 for clock-v2/balanced/fidelity, and 1440 for resilient-centered/resilient-v2. The separately named resilient-1200-centered uses target 1200. Enable CaptureUnderflowTrace only on a specimen that actually provides Report 8.

For the matched full-window single run:

```powershell
$trialArgs = @{
    SourceDeviceId = $SourceRenderEndpoint
    SinkDeviceId = $SinkCaptureEndpoint
    Seconds = 300
    BufferMs = 40
    Signal = 'tone'
    ToneFrequency = 997
    ToneAnalysisSkipSeconds = 0
    AllowInitialSilenceFrames = 480
    RequireWifiDiagnostics = $true
    CaptureAudioDiagnostics = $true
    CaptureUsbTransportDiagnostics = $true
    CaptureUnderflowTrace = $true
    ExpectedTargetFrames = 1200
    EvidenceDirectory = $NewEvidenceDirectory
}
& ./experiments/widac/audio-udp/host/run_trial.ps1 @trialArgs
```

Store exact Source/Sink build and installation receipts beside the trial. The single-trial script does not infer those image identities. Package each lifecycle series with the existing package_capture_lifecycle_series.py tool; keep WAV/raw equality checks and immutable original manifests.

## Profile choices and observability

The [profile guide](experiments/widac/audio-udp/firmware/ADAPTIVE-PROFILES.md) is authoritative for compiled choices. Keep original and clock-v2 controls. The old integrated-low/balanced/resilient profiles remain available as measured alternatives; their names do not imply that they were selected.

Balanced-centered and resilient-centered use finite guarded packet reserves, separate fixed audio-ring targets and a centered USB eligibility policy. Balanced-v2 and resilient-v2 retain those settings while restoring predecessor v2 controller dynamics and disabling the rate observer and feedforward. Resilient-1200-centered retains the 20/40 ms reserve and changes only resilient-centered's ring target from 1440 to 1200. Its final long-run result must be consulted. The separately labelled balanced-hybrid-centered image uses balanced-centered with the existing USB hybrid flag enabled, matching the modeled interruption experiment. Fidelity-centered and fidelity-v2 change only their corresponding interpolation kernel to FIR16. The matched short qualification found a trade-off: balanced-v2 reduced jitter gaps but increased ring hard zeros during 30 ms stalls. Retain centered controls and consult the final long-run result manifest before selecting an image. Compare identical buffer and USB settings when changing controller dynamics.

For each physical quality comparison, render the same common unprocessed source fixtures—speech_stereo_source.wav, music_stereo_source.wav and sweep_stereo_source.wav—through the same authenticated Source image and host settings. Change only the receiver profile: balanced-centered versus fidelity-centered, or balanced-v2 versus fidelity-v2. Retain the complete output and startup diagnostics. Processed cubic/FIR audition WAVs are for separate offline kernel listening; using them as physical inputs would add another conversion and obscure this comparison.

Ordinary Source packet production still uses the legacy Q16 linear ASRC at a 720-frame target. The spectral rows and processed auditions evaluate one isolated receiver kernel, not the complete two-ASRC, transport and USB/host path. The new rounded-linear Q32 row is not the legacy Source interpolator. Complete-chain quality and audibility remain unqualified.

The legacy linear interpolator, rounded linear, cubic, FIR8 and FIR16 have different frequency/error/cost trade-offs. Actual target cycle cost and subjective preference remain to be measured. Recovery is OFF in the selected clean-path profiles. Guarded recovery reduced some return seams but made some missing speech spans worse than zeros in the synthetic comparison. The six guarded-mode auditions had no additional guarded rejections; base readiness/fit gates still selected hold in some cases. They demonstrate the measured return-fade behaviour, not successful added discrimination of unpredictable input. The current AR2 coefficient bound also prevents faithful sinusoidal prediction below approximately 492 Hz; its contribution to the recorded speech error has not been measured.

Compact RX can save 16,392 bytes by omitting the otherwise unused Source ring. It is incompatible with duplex, which needs both rings. No profile assumes PSRAM. The reverse task has an 8192-byte startup stack allocation; measured static sections alone do not include that stack, UAC heap allocations, lwIP queues or all runtime state.

Runtime diagnostic builds print callback/lock histograms, heap and stack information through the configured diagnostic console. Collect them only through an already available authorized local connection. A console log absent from the local setup is missing evidence; it is not a zero-cost measurement. Reports 1–8 keep their original layouts and forward-path meanings. The Source TX profile's 960-frame forward metadata is not the reverse capture target: the experimental reverse Source capture uses 1200 frames, and the reverse Sink source ASRC uses 720 frames.

Generation fencing does not retract audio already accepted into the TinyUSB microphone FIFO, a DWC2 packet or host buffers. The current component does not provide a demonstrated consumer-safe FIFO flush. Calling the public clear function from the application could race class-owned FIFO reads; no speculative flush is enabled. Retain this stale-audio boundary when evaluating reconnection.

## Bidirectional evaluator

run_duplex_trial.ps1 opens two distinct render endpoints and two distinct capture endpoints concurrently. It verifies the two physical USB composites and role reports, checks and preserves all four exact duplex build/app-install receipts with file hashes, retains independent forward 997 Hz and reverse 1499 Hz WAVs, and computes their common-host capture interval from valid WASAPI QPC timestamps. Its receipt always retains HOLD; it cannot certify reverse firmware counters from the unchanged forward HID reports.

Pass the actual four endpoint IDs, the two role build receipts and the two matching local application-install receipts. Begin with InspectOnly, then invoke the same finite 30 s configuration without that switch. It never flashes, opens a COM port or changes radio configuration.

Common capture-clock overlap proves only the observed simultaneous capture interval. It is not a sample-correspondence oracle or source-to-host latency measurement. Preserve the existing capture utility's raw strict outcomes, including its inapplicable sequence-oracle limitation. Capture full beginnings and both render-process lifetimes. Reverse task logs are needed to separate reverse network loss, ring starvation, lock rejection and generated zeros.

Microsoft's [GetBuffer specification](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudiocaptureclient-getbuffer) defines its QPC positions in 100 ns units at the first frame of each packet; the evaluator rejects the overlap inference when timestamp errors are present.

## What to return

Return exact source/tree/config/ELF/app identities, installation/readback receipts, original WAV/raw files, host/HID/optional runtime logs, per-run and per-cycle original outcomes, calibrated latency observations and file hashes. Separate generated concealment, hard zeros, original packet delivery, deliberate silence and USB transfer uncertainty.

For every failure, retain the earliest useful event window, the preceding state, source/Sink generation, actual buffer settings and a matched control. Report missing evidence explicitly. Physical acceptance remains HOLD until the unchanged local gates are satisfied and the owner accepts the product.

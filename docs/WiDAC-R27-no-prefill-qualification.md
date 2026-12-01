# WiDAC R27 no-prefill capture-start qualification

**Disposition: NOT RUN — Draft/HOLD.** The corrected R27 image has been built and validated locally, but has not been physically installed or tested. The earlier R27 image on Sharpie has a mismatched diagnostic network tag and is not suitable for this comparison.

## Intended configuration

| Role | Board | Firmware identity |
|---|---|---|
| UDP Source / WASAPI render | Blankie | Channel-13 Source, SHA-256 `a4c738a879a9d669d0a9cb3e21c64d39cc01b3b2ae86069652f73607bccf2b07` |
| UDP Sink / WASAPI capture | Sharpie (pink-marked) | Corrected R27 Sink, SHA-256 `846b15561cf6436727199f25613ffd76855e13c3f1247a06c95016e1bb46f1cb` |

The corrected R27 Sink image is 803,728 bytes, built with ESP-IDF 5.5.6 and the `R18-CH13` network tag. Its relevant configuration is `CONFIG_UAC_MIC_PREFILL_ON_START=n`; the normal/default profile remains unchanged. The test changes only this startup-prefill setting relative to the R26 Sink baseline. Do not treat the earlier mismatched-tag R27 build as a test specimen.

Install R27 on Sharpie as an application-only write at `0x10000`, verify the written image, then reset it into normal mode. Do not alter the bootloader, partition table, or eFuses. Confirm the selected Windows endpoints are still the intended 48 kHz, stereo render and capture endpoints before starting. The runner records the firmware hashes supplied on its command line; it does not read firmware identity from either board. Verify the flashed app hash from installation evidence, then pass those exact identities to the runner.

## Test procedure

Build the Windows host utility first if `experiments/widac/audio-udp/host/bin/Release/net8.0-windows/WiDACHost.dll` is absent. Keep Blankie's source render session open for the entire series while the runner starts and stops only Sharpie's capture stream. The 20-cycle test uses a deterministic 997 Hz tone at 0.1 peak, exclusive PCM16 stereo 48 kHz capture, a 40 ms requested WASAPI buffer, and 20 independent 10-second capture starts.

From the repository root in PowerShell:

```powershell
$evidence = 'evidence/widac-audio-udp/physical/r27-capture-lifecycle-20x10s-20261201'
& .\experiments\widac\audio-udp\host\run_capture_lifecycle_series.ps1 `
  -SourceDeviceId '{0.0.0.00000000}.{aaaef285-95d6-4440-ad60-814fc7a86017}' `
  -SinkDeviceId '{0.0.1.00000000}.{bd45731c-286f-40b4-9a3e-fa5f5cb44dbd}' `
  -SourceFirmwareSha256 'a4c738a879a9d669d0a9cb3e21c64d39cc01b3b2ae86069652f73607bccf2b07' `
  -SinkFirmwareSha256 '846b15561cf6436727199f25613ffd76855e13c3f1247a06c95016e1bb46f1cb' `
  -EvidenceRoot $evidence -Cycles 20 -Seconds 10 -BufferMs 40 -ToneFrequency 997 `
  -CaptureUsbTransportDiagnostics
python .\experiments\widac\audio-udp\tools\package_capture_lifecycle_series.py --run-dir $evidence
```

The evidence directory must not already exist; choose a new dated directory if it does. The packager checks each WAV data chunk against its raw PCM sidecar before creating the compressed archive and manifest. Keep the per-cycle WAV, receipts, HID logs, host diagnostics, archive manifest, and archive receipt. Do not infer exact sample continuity from this tone test: the paired boards' asynchronous sample-rate conversion makes an exact source-to-capture PCM oracle inapplicable.

## Unchanged outcome criteria

Use the R26 criteria without relaxing thresholds after observing R27:

- **PASS for the prefill hypothesis:** at most 2 of 20 first captured 10 ms windows are exactly silent; every cycle passes the existing first-20-ms startup policy; and no new hard or steady-state underflow, USB/host discontinuity, FIFO starvation, or UDP loss appears.
- **FAIL:** more than 2 first windows are exactly silent; any reproducible startup-policy failure occurs; or disabling prefill introduces FIFO starvation, dropouts, host faults, or steady-state underflow.
- **INCONCLUSIVE:** firmware or endpoint identity is uncertain, a capture is truncated, required diagnostics are missing or gapped, or another material setup parameter differs.

Report all three separately: the raw first-window analysis, each cycle's strict outcome, and the aggregate series outcome. A passing 100 ms tone analysis alone is not a pass. This experiment addresses the UAC microphone FIFO prefill hypothesis; it does not resolve the separate R26 steady-state ring-underflow observations or establish ASRC sample identity.

## Baseline evidence

R26 used the same endpoints, source tone, capture mode, duration, requested buffer, and cycle count. It completed 20/20 cycles with clean host positions and UDP counters, but the series outcome was **FAIL**: 15 PASS and 5 FAIL under the declared startup policy, and 19/20 first 10 ms capture windows were exactly silent. The R26 machine-readable summary is [`series-summary.json`](../evidence/widac-audio-udp/physical/r26-capture-lifecycle-20x10s-20261201/series-summary.json); the corresponding startup analysis and qualification are documented in [`WiDAC-R26-capture-startup-investigation.md`](WiDAC-R26-capture-startup-investigation.md).

No corrected R27 physical result is recorded by this document. Update it only after the corrected image is installed, its identity is established, and the complete run has produced retained evidence.

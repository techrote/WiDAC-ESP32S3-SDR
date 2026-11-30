$ErrorActionPreference = 'Stop'

$player = Join-Path $PSScriptRoot 'bin\Release\net8.0-windows\WiDACHost.dll'
$capture = Join-Path $PSScriptRoot '..\host-capture\bin\Release\net8.0-windows\UsbAudioCapture.dll'
if (!(Test-Path $player) -or !(Test-Path $capture)) {
    throw 'Build WiDACHost and UsbAudioCapture in Release before running the offline checks.'
}

$flashScript = Join-Path $PSScriptRoot '..\firmware\flash-app.ps1'
$parseTokens = $null
$parseErrors = $null
[System.Management.Automation.Language.Parser]::ParseFile($flashScript, [ref]$parseTokens, [ref]$parseErrors) | Out-Null
if ($parseErrors.Count -ne 0) {
    throw "Application installer has PowerShell parse errors: $($parseErrors -join '; ')"
}
$idleScript = Join-Path $PSScriptRoot 'run_idle_pair.ps1'
$idleTokens = $null
$idleErrors = $null
[System.Management.Automation.Language.Parser]::ParseFile($idleScript, [ref]$idleTokens, [ref]$idleErrors) | Out-Null
if ($idleErrors.Count -ne 0) {
    throw "Paired idle capture utility has PowerShell parse errors: $($idleErrors -join '; ')"
}
$trialScript = Join-Path $PSScriptRoot 'run_trial.ps1'
$trialTokens = $null
$trialErrors = $null
[System.Management.Automation.Language.Parser]::ParseFile($trialScript, [ref]$trialTokens, [ref]$trialErrors) | Out-Null
if ($trialErrors.Count -ne 0) {
    throw "Physical trial utility has PowerShell parse errors: $($trialErrors -join '; ')"
}
$startupPolicy = Join-Path $PSScriptRoot 'TrialStartupPolicy.ps1'
$startupTokens = $null
$startupErrors = $null
[System.Management.Automation.Language.Parser]::ParseFile($startupPolicy, [ref]$startupTokens, [ref]$startupErrors) | Out-Null
if ($startupErrors.Count -ne 0) {
    throw "Trial startup policy has PowerShell parse errors: $($startupErrors -join '; ')"
}
. $startupPolicy

function New-TestStartupCapture([int]$PacketNumber = 1, [int]$PacketCount = 1,
    [int]$ElapsedMicroseconds = 14500, [int]$DevicePositionGapFrames = 0) {
    [pscustomobject]@{
        discontinuityPacketCount = $PacketCount
        dataDiscontinuityEvents = @([pscustomobject]@{
            packetNumber = $PacketNumber; flags = 'DataDiscontinuity'; elapsedMicroseconds = $ElapsedMicroseconds
        })
        strictOutcomeReasons = @('wasapi_data_discontinuity')
        recordingDisposition = 'PASS'; enoughFrames = $true; error = $null
        silentPacketCount = 0; timestampErrorPacketCount = 0
        devicePositionDiscontinuityCount = if ($DevicePositionGapFrames -eq 0) { 0 } else { 1 }
        devicePositionGapFrames = $DevicePositionGapFrames; devicePositionOverlapFrames = 0
        bufferErrorCount = 0; eventTimeoutCount = 0; hostServiceDeadlineMissCount = 0
    }
}
$startupFlag = Get-WasapiStartupDiscontinuityDisposition (New-TestStartupCapture)
$laterFlag = Get-WasapiStartupDiscontinuityDisposition (New-TestStartupCapture -PacketNumber 2 -ElapsedMicroseconds 20000)
$repeatedFlag = Get-WasapiStartupDiscontinuityDisposition (New-TestStartupCapture -PacketCount 2)
$gappedFlag = Get-WasapiStartupDiscontinuityDisposition (New-TestStartupCapture -DevicePositionGapFrames 480)
if ($startupFlag.disposition -ne 'ACCEPTED-STARTUP-EVENT' -or
    $laterFlag.disposition -ne 'FAIL' -or $repeatedFlag.disposition -ne 'FAIL' -or
    $gappedFlag.disposition -ne 'FAIL') {
    throw 'Startup-only WASAPI discontinuity policy accepted a later, repeated or position-gapped event.'
}
$initialUnderflow = Get-FirmwareStartupUnderflowDisposition 480 0
$tooManyStartupFrames = Get-FirmwareStartupUnderflowDisposition 481 0
$steadyUnderflow = Get-FirmwareStartupUnderflowDisposition 480 48
if ($initialUnderflow.disposition -ne 'ACCEPTED-STARTUP-EVENT' -or
    $tooManyStartupFrames.disposition -ne 'FAIL' -or $steadyUnderflow.disposition -ne 'FAIL') {
    throw 'Startup underflow policy accepted excess or steady-state missing frames.'
}

$scratch = Join-Path $env:TEMP ('widac-offline-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $scratch | Out-Null

$prefillAccepted = Get-FirmwareStartupPrefillDisposition 960 0 960 0 960 0 0 2
$hardUnderflowFailed = Get-FirmwareStartupPrefillDisposition 960 0 480 480 960
$prefillLimitFailed = Get-FirmwareStartupPrefillDisposition 1440 0 1440 0 960
$steadyPrefillFailed = Get-FirmwareStartupPrefillDisposition 960 480 960 0 960
$inconsistentPrefillFailed = Get-FirmwareStartupPrefillDisposition 961 0 960 0 960
$resetPrefillAccepted = Get-FirmwareStartupPrefillDisposition `
    -FullWindowFrames 960 -SteadyStateFrames 0 -PrefillWaitFrames 480 -HardUnderflowFrames 0 `
    -TargetFrames 960 -SessionResetSilenceFrames 480 -SessionResetSilenceEvents 1 `
    -PrefillWaitEvents 1 -SessionResetSilenceAtStart $true
$lateResetFailed = Get-FirmwareStartupPrefillDisposition `
    -FullWindowFrames 960 -SteadyStateFrames 0 -PrefillWaitFrames 480 -HardUnderflowFrames 0 `
    -TargetFrames 960 -SessionResetSilenceFrames 480 -SessionResetSilenceEvents 1 `
    -PrefillWaitEvents 1 -SessionResetSilenceAtStart $false
$repeatedResetFailed = Get-FirmwareStartupPrefillDisposition `
    -FullWindowFrames 960 -SteadyStateFrames 0 -PrefillWaitFrames 0 -HardUnderflowFrames 0 `
    -TargetFrames 960 -SessionResetSilenceFrames 960 -SessionResetSilenceEvents 2 `
    -SessionResetSilenceAtStart $true
if ($prefillAccepted.disposition -ne 'ACCEPTED-STARTUP-PREFILL' -or
    $hardUnderflowFailed.disposition -ne 'FAIL' -or $prefillLimitFailed.disposition -ne 'FAIL' -or
    $steadyPrefillFailed.disposition -ne 'FAIL' -or $inconsistentPrefillFailed.disposition -ne 'FAIL' -or
    $resetPrefillAccepted.disposition -ne 'ACCEPTED-STARTUP-RESET-PREFILL' -or
    $lateResetFailed.disposition -ne 'FAIL' -or $repeatedResetFailed.disposition -ne 'FAIL') {
    throw 'Startup prefill/session-reset policy accepted hard underflow, excess prefill, late reset silence, repeated resets, steady-state silence, or inconsistent counters.'
}

$startupDiagnosticsLog = Join-Path $scratch 'startup-diagnostics.jsonl'
$sampleStart = [DateTimeOffset]::Parse('2026-01-01T00:00:00.900Z')
$sampleMiddle = [DateTimeOffset]::Parse('2026-01-01T00:00:01.200Z')
$sampleEnd = [DateTimeOffset]::Parse('2026-01-01T00:00:01.600Z')
$startupSamples = @(
    [ordered]@{ eventType='audio_startup_diagnostics_state'; observedUtc=$sampleStart; elapsedSeconds=0.9; role='sink'; reportVersion=2; uptimeMs=900; prefillWaitFrames=4294967290; prefillWaitEvents=4294967295; hardUnderflowFrames=0; hardUnderflowEvents=0; sessionResetSilenceFrames=0; sessionResetSilenceEvents=0; lastSessionResetSilenceUptimeMs=0; targetFrames=960; callbackFrames=480 },
    [ordered]@{ eventType='audio_startup_diagnostics_state'; observedUtc=$sampleMiddle; elapsedSeconds=1.2; role='sink'; reportVersion=2; uptimeMs=1200; prefillWaitFrames=4294967290; prefillWaitEvents=4294967295; hardUnderflowFrames=0; hardUnderflowEvents=0; sessionResetSilenceFrames=0; sessionResetSilenceEvents=0; lastSessionResetSilenceUptimeMs=0; targetFrames=960; callbackFrames=480 },
    [ordered]@{ eventType='audio_startup_diagnostics_state'; observedUtc=$sampleEnd; elapsedSeconds=1.6; role='sink'; reportVersion=2; uptimeMs=1600; prefillWaitFrames=954; prefillWaitEvents=1; hardUnderflowFrames=0; hardUnderflowEvents=0; sessionResetSilenceFrames=0; sessionResetSilenceEvents=0; lastSessionResetSilenceUptimeMs=0; targetFrames=960; callbackFrames=480 }
)
[IO.File]::WriteAllLines($startupDiagnosticsLog, @($startupSamples | ForEach-Object { $_ | ConvertTo-Json -Compress }))
$startupWindow = Get-AudioStartupDiagnosticsWindow -LogPath $startupDiagnosticsLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.400Z'))
$missingStartupBoundary = Get-AudioStartupDiagnosticsWindow -LogPath $startupDiagnosticsLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.700Z'))
if ($startupWindow.outcome -ne 'PASS' -or $startupWindow.prefillWaitFrames -ne 960 -or
    $startupWindow.prefillWaitEvents -ne 2 -or $startupWindow.hardUnderflowFrames -ne 0 -or
    $missingStartupBoundary.outcome -ne 'INCONCLUSIVE') {
    throw 'ASRC startup diagnostic window failed boundary, wraparound, or missing-boundary checks.'
}

$resetStartupLog = Join-Path $scratch 'reset-startup-diagnostics.jsonl'
$resetSamples = @(
    [ordered]@{ eventType='audio_startup_diagnostics_state'; observedUtc=$sampleStart; elapsedSeconds=0.9; role='sink'; reportVersion=2; uptimeMs=900; prefillWaitFrames=0; prefillWaitEvents=0; hardUnderflowFrames=0; hardUnderflowEvents=0; sessionResetSilenceFrames=0; sessionResetSilenceEvents=0; lastSessionResetSilenceUptimeMs=0; targetFrames=960; callbackFrames=480 },
    [ordered]@{ eventType='audio_startup_diagnostics_state'; observedUtc=$sampleMiddle; elapsedSeconds=1.2; role='sink'; reportVersion=2; uptimeMs=1200; prefillWaitFrames=0; prefillWaitEvents=0; hardUnderflowFrames=0; hardUnderflowEvents=0; sessionResetSilenceFrames=480; sessionResetSilenceEvents=1; lastSessionResetSilenceUptimeMs=1010; targetFrames=960; callbackFrames=480 },
    [ordered]@{ eventType='audio_startup_diagnostics_state'; observedUtc=$sampleEnd; elapsedSeconds=1.6; role='sink'; reportVersion=2; uptimeMs=1600; prefillWaitFrames=0; prefillWaitEvents=0; hardUnderflowFrames=0; hardUnderflowEvents=0; sessionResetSilenceFrames=480; sessionResetSilenceEvents=1; lastSessionResetSilenceUptimeMs=1010; targetFrames=960; callbackFrames=480 }
)
[IO.File]::WriteAllLines($resetStartupLog, @($resetSamples | ForEach-Object { $_ | ConvertTo-Json -Compress }))
$resetStartupWindow = Get-AudioStartupDiagnosticsWindow -LogPath $resetStartupLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.400Z'))
if ($resetStartupWindow.outcome -ne 'PASS' -or $resetStartupWindow.sessionResetSilenceFrames -ne 480 -or
    !$resetStartupWindow.sessionResetSilenceAtStart -or
    $resetStartupWindow.sessionResetSilenceOffsetFromStartMilliseconds -lt 0 -or
    $resetStartupWindow.sessionResetSilenceOffsetFromStartMilliseconds -gt 250) {
    throw 'The one-callback session-reset silence was not bounded to the declared startup interval.'
}

function Invoke-JsonTool([string]$dll, [string[]]$arguments, [int]$expectedExit = 0) {
    $lines = & dotnet $dll @arguments
    $actualExit = $LASTEXITCODE
    $json = ($lines -join "`n") | ConvertFrom-Json
    if ($actualExit -ne $expectedExit) {
        throw "Unexpected exit $actualExit from $dll; expected $expectedExit."
    }
    return $json
}

function Get-WavPcmDataOffset([byte[]]$wavBytes) {
    if ([Text.Encoding]::ASCII.GetString($wavBytes, 0, 4) -ne 'RIFF' -or
        [Text.Encoding]::ASCII.GetString($wavBytes, 8, 4) -ne 'WAVE') {
        throw 'The generated source is not a RIFF/WAVE file.'
    }
    $offset = 12
    while ($offset + 8 -le $wavBytes.Length) {
        $chunkName = [Text.Encoding]::ASCII.GetString($wavBytes, $offset, 4)
        $chunkSize = [BitConverter]::ToUInt32($wavBytes, $offset + 4)
        if ($chunkName -eq 'data') { return ($offset + 8) }
        $offset += 8 + $chunkSize + ($chunkSize % 2)
    }
    throw 'No data chunk was found in the generated WAV.'
}

$sequenceWav = Join-Path $scratch 'sequence.wav'
Invoke-JsonTool $player @('--generate', '--wav', $sequenceWav, '--seconds', '3') | Out-Null
$sequence = Invoke-JsonTool $capture @('--analyze-sequence', [IO.Path]::ChangeExtension($sequenceWav, '.raw'))
if ($sequence.result.outcome -ne 'PASS' -or $sequence.result.validSequenceFrames -ne 144000) {
    throw 'Generated indexed sequence did not pass the capture oracle.'
}

$toneWav = Join-Path $scratch 'tone.wav'
Invoke-JsonTool $player @('--generate-tone', '--wav', $toneWav, '--seconds', '5', '--frequency', '997', '--amplitude', '0.1') | Out-Null
$tone = Invoke-JsonTool $player @('--analyze-tone', '--wav', $toneWav, '--frequency', '997')
if ($tone.outcome -ne 'PASS') { throw 'Generated tone did not pass the tone analyzer.' }

$wrongFrequency = Invoke-JsonTool $player @('--analyze-tone', '--wav', $toneWav, '--frequency', '1000') 4
if ($wrongFrequency.outcome -ne 'FAIL') { throw 'Wrong tone frequency unexpectedly passed.' }

$driftToneWav = Join-Path $scratch 'slow-rate-drift-tone.wav'
Invoke-JsonTool $player @('--generate-tone', '--wav', $driftToneWav, '--seconds', '5', '--frequency', '996.5', '--amplitude', '0.1') | Out-Null
$driftTone = Invoke-JsonTool $player @('--analyze-tone', '--wav', $driftToneWav, '--frequency', '997')
if ($driftTone.outcome -ne 'PASS' -or $driftTone.toneWindowMs -ne 250) {
    throw 'Small slow clock-rate drift caused a false tone rejection.'
}

$sweepToneWav = Join-Path $scratch 'slow-frequency-sweep-tone.wav'
Invoke-JsonTool $player @('--generate-tone', '--wav', $sweepToneWav, '--seconds', '5', '--frequency', '996', '--frequency-end', '998', '--amplitude', '0.1') | Out-Null
$sweepTone = Invoke-JsonTool $player @('--analyze-tone', '--wav', $sweepToneWav, '--frequency', '997')
if ($sweepTone.outcome -ne 'PASS' -or $sweepTone.minimumEstimatedFrequencyHz -gt 996.5 -or
    $sweepTone.maximumEstimatedFrequencyHz -lt 997.5) {
    throw 'Windowed tone analysis did not track a slow frequency sweep around the nominal pitch.'
}

$toneBytes = [IO.File]::ReadAllBytes($toneWav)
if ($toneBytes.Length -lt 44 + 5 * 48000 * 4) { throw 'Generated WAV is unexpectedly short.' }
$dataOffset = Get-WavPcmDataOffset $toneBytes
$startupBytes = [byte[]]$toneBytes.Clone()
[Array]::Clear($startupBytes, $dataOffset, 4800 * 4)
$startupWav = Join-Path $scratch 'startup-silence.wav'
[IO.File]::WriteAllBytes($startupWav, $startupBytes)
$startupUntrimmed = Invoke-JsonTool $player @('--analyze-tone', '--wav', $startupWav, '--frequency', '997') 4
$startupTrimmed = Invoke-JsonTool $player @('--analyze-tone', '--wav', $startupWav, '--frequency', '997', '--skip-seconds', '0.1')
if ($startupUntrimmed.outcome -ne 'FAIL' -or $startupTrimmed.outcome -ne 'PASS' -or $startupTrimmed.skippedFrames -ne 4800) {
    throw 'The declared startup analysis boundary did not behave as specified.'
}
$silentBytes = [byte[]]$toneBytes.Clone()
[Array]::Clear($silentBytes, $dataOffset, $silentBytes.Length - $dataOffset)
$silentWav = Join-Path $scratch 'silence.wav'
[IO.File]::WriteAllBytes($silentWav, $silentBytes)
$silence = Invoke-JsonTool $player @('--analyze-tone', '--wav', $silentWav, '--frequency', '997') 4
if ($silence.outcome -ne 'FAIL') { throw 'Silence unexpectedly passed.' }

$gapBytes = [byte[]]$toneBytes.Clone()
$gapStart = $dataOffset + (2 * 48000 * 4)
[Array]::Clear($gapBytes, $gapStart, 240 * 4)
$gapWav = Join-Path $scratch 'gap.wav'
[IO.File]::WriteAllBytes($gapWav, $gapBytes)
$gap = Invoke-JsonTool $player @('--analyze-tone', '--wav', $gapWav, '--frequency', '997') 4
if ($gap.outcome -ne 'FAIL' -or $gap.attenuatedWindows -eq 0 -or
    @($gap.attenuatedWindowRuns).Count -ne 1 -or
    [math]::Abs([double]$gap.attenuatedWindowRuns[0].startSeconds - 2.0) -gt 0.001 -or
    $gap.attenuatedWindowRuns[0].windowCount -ne 1) {
    throw 'A synthetic 5 ms attenuation was not detected.'
}

$captureChecks = Invoke-JsonTool $capture @('--self-check')
if ($captureChecks.outcome -ne 'PASS' -or $captureChecks.captureQualification.outcome -ne 'PASS') {
    throw 'The WASAPI recorder offline acceptance checks failed.'
}

$sharedToneTests = Join-Path $PSScriptRoot '..\tools'
& python -m unittest discover -s $sharedToneTests -p 'test_shared_tone.py' -v
if ($LASTEXITCODE -ne 0) { throw 'The shared-mode tone analyzer offline tests failed.' }

$hidChecks = Invoke-JsonTool $player @('--hid-self-check')
if ($hidChecks.outcome -ne 'PASS' -or ($hidChecks.acceptedVersions -join ',') -ne '1,2' -or
    !$hidChecks.unsupportedVersionRejected -or !$hidChecks.wrongReportIdRejected -or
    !$hidChecks.missingReportsFail -or !$hidChecks.timeoutsFail -or
    !$hidChecks.timestampedTimeoutEventsChecked -or !$hidChecks.readRecoveryEventsChecked -or !$hidChecks.sequenceGapsFail -or
    !$hidChecks.featureReportParserChecked -or !$hidChecks.featureCapabilitySelectionChecked -or !$hidChecks.pnpInstanceMatchingChecked -or
    !$hidChecks.wifiDiagnosticsFeatureFieldsChecked -or !$hidChecks.wifiIdentifierPseudonymizationChecked -or
    !$hidChecks.wifiFeatureReport4CapabilityChecked -or !$hidChecks.wifiFeatureOutcomeGatingChecked -or
    !$hidChecks.audioDiagnosticsFeatureFieldsChecked -or !$hidChecks.audioStartupClassificationFeatureFieldsChecked -or
    !$hidChecks.timestampedCounterWindowWraparoundChecked -or !$hidChecks.missingCounterWindowBoundaryInconclusive -or
    !$hidChecks.statusSequenceGapInWindowInconclusive) {
    throw 'HID v1/v2 report parsing self-check failed.'
}

$wifiTools = Join-Path $PSScriptRoot '..\tools'
& python -m unittest discover -s $wifiTools -p 'test_wifi_feature_correlation.py' -v
if ($LASTEXITCODE -ne 0) { throw 'The source/sink Wi-Fi telemetry correlation tests failed.' }

& python -m unittest discover -s $wifiTools -p 'test_hid_report_descriptor.py' -v
if ($LASTEXITCODE -ne 0) { throw 'The HID report descriptor regression test failed.' }

@{
    schema = 'widac-offline-check-v1'
    outcome = 'PASS'
    hardwareAccessed = $false
    hidReportDescriptorChecked = $true
    checks = @('app-only installer, paired idle capture, startup qualification policy and physical trial PowerShell syntax', 'startup-only WASAPI discontinuity allowance rejects later, repeated and position-gapped events', 'ASRC prefill and intentional session-reset silence are separated from hard underflow with bounded startup rules', 'source/sink Wi-Fi identity and UDP tuple correlation PASS/FAIL/INCONCLUSIVE cases', 'sequence generator/oracle', 'frequency-tracking windowed tone analyzer', 'wrong-frequency rejection', 'slow clock-rate drift acceptance', 'slow ±1 Hz sweep tracking', 'startup exclusion receipt', 'silence rejection', '5ms gap rejection and timestamped attenuation interval', 'WASAPI capture self-check', 'shared float/PCM16 tone analysis, silence and wrong-frequency rejection', 'HID v1/v2 framing and strict missing/timeout/gap verdicts', 'HID timestamped timeout and recovery event records', 'USB/HID and Wi-Fi socket Feature report parsers plus unique-capability selection', 'PnP instance matching selects the HID interface associated with the selected audio endpoint', 'timestamped in-window firmware counter deltas with wraparound', 'missing counter-window boundaries are inconclusive', 'HID report gaps inside the counter window are inconclusive')
    sequenceFrames = $sequence.result.validSequenceFrames
    gapWindowsRejected = $gap.attenuatedWindows
    scratchDirectory = $scratch
} | ConvertTo-Json -Depth 5

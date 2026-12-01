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
$lifecycleSeriesScript = Join-Path $PSScriptRoot 'run_lifecycle_series.ps1'
$lifecycleTokens = $null
$lifecycleErrors = $null
[System.Management.Automation.Language.Parser]::ParseFile($lifecycleSeriesScript, [ref]$lifecycleTokens, [ref]$lifecycleErrors) | Out-Null
if ($lifecycleErrors.Count -ne 0) {
    throw "Lifecycle series utility has PowerShell parse errors: $($lifecycleErrors -join '; ')"
}
$persistentCaptureSeriesScript = Join-Path $PSScriptRoot 'run_capture_lifecycle_series.ps1'
$persistentCaptureTokens = $null
$persistentCaptureErrors = $null
[System.Management.Automation.Language.Parser]::ParseFile($persistentCaptureSeriesScript, [ref]$persistentCaptureTokens, [ref]$persistentCaptureErrors) | Out-Null
if ($persistentCaptureErrors.Count -ne 0) {
    throw "Persistent-source capture lifecycle utility has PowerShell parse errors: $($persistentCaptureErrors -join '; ')"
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

$preStartProbePath = Join-Path $scratch 'pre-start-report6.jsonl'
$preStartProbeRecord = [ordered]@{
    eventType = 'audio_startup_diagnostics_state'
    role = 'sink'
    reportVersion = 4
    observedUtc = '2026-11-30T00:00:00.000Z'
    streamStartGeneration = 17
    streamActive = $false
    asrcPrimed = $true
} | ConvertTo-Json -Compress
$preStartWriterStream = [System.IO.File]::Open($preStartProbePath, [System.IO.FileMode]::Create,
    [System.IO.FileAccess]::Write, [System.IO.FileShare]::Read)
$preStartWriter = [System.IO.StreamWriter]::new($preStartWriterStream, [System.Text.UTF8Encoding]::new($false))
$preStartWriter.WriteLine($preStartProbeRecord)
$preStartWriter.Flush()
$preStartProbeProcess = [System.Diagnostics.Process]::GetCurrentProcess()
$preStartProbe = Wait-ForHidFeatureEvent -Path $preStartProbePath `
    -EventType 'audio_startup_diagnostics_state' -Process $preStartProbeProcess -TimeoutMilliseconds 1000
$missingPreStartProbe = Wait-ForHidFeatureEvent -Path (Join-Path $scratch 'missing-report6.jsonl') `
    -EventType 'audio_startup_diagnostics_state' -Process $preStartProbeProcess -TimeoutMilliseconds 0
$preStartWriter.Dispose()
if ($preStartProbe.reportVersion -ne 4 -or $preStartProbe.role -ne 'sink' -or
    $preStartProbe.streamStartGeneration -ne 17 -or $null -ne $missingPreStartProbe) {
    throw 'The pre-Start Feature report handshake failed to select a fresh Sink report or mark a missing baseline.'
}

$prefillAccepted = Get-FirmwareStartupPrefillDisposition 960 0 960 0 960 0 0 2
$hardUnderflowFailed = Get-FirmwareStartupPrefillDisposition 960 0 480 480 960
$prefillLimitFailed = Get-FirmwareStartupPrefillDisposition 1440 0 1440 0 960
$steadyPrefillFailed = Get-FirmwareStartupPrefillDisposition 960 480 960 0 960
$inconsistentPrefillFailed = Get-FirmwareStartupPrefillDisposition 961 0 960 0 960
$resetPrefillAccepted = Get-FirmwareStartupPrefillDisposition `
    -FullWindowFrames 960 -SteadyStateFrames 0 -PrefillWaitFrames 480 -HardUnderflowFrames 0 `
    -TargetFrames 960 -SessionResetSilenceFrames 480 -SessionResetSilenceEvents 1 `
    -PrefillWaitEvents 1 -SessionResetSilenceAtStart $true
$splitBoundaryResetPrefillAccepted = Get-FirmwareStartupPrefillDisposition `
    -FullWindowFrames 480 -SteadyStateFrames 0 -PrefillWaitFrames 480 -HardUnderflowFrames 0 `
    -TargetFrames 960 -SessionResetSilenceFrames 480 -SessionResetSilenceEvents 1 `
    -PrefillWaitEvents 1 -SessionResetSilenceAtStart $true `
    -PrefillWaitOffsetFromStartMilliseconds 100 `
    -SessionResetSilenceOffsetFromStartMilliseconds -40 `
    -CounterWindowStartAgeMilliseconds 9.56 -CounterWindowEndAgeMilliseconds 61.93 `
    -CaptureDurationMilliseconds 10040
$startupCounterBoundaryAmbiguous = Get-FirmwareStartupPrefillDisposition `
    -FullWindowFrames 480 -SteadyStateFrames 0 -PrefillWaitFrames 480 -HardUnderflowFrames 0 `
    -TargetFrames 960 -PrefillWaitEvents 1 -SessionResetSilenceAtStart $false `
    -PrefillWaitOffsetFromStartMilliseconds -10.5 `
    -CounterWindowStartAgeMilliseconds 9.5 -CounterWindowEndAgeMilliseconds 50 `
    -CaptureDurationMilliseconds 10000
$startupCounterBoundaryMismatch = Get-FirmwareStartupPrefillDisposition `
    -FullWindowFrames 960 -SteadyStateFrames 0 -PrefillWaitFrames 480 -HardUnderflowFrames 0 `
    -TargetFrames 960 -SessionResetSilenceFrames 480 -SessionResetSilenceEvents 1 `
    -PrefillWaitEvents 1 -SessionResetSilenceAtStart $true `
    -PrefillWaitOffsetFromStartMilliseconds -3.7 `
    -SessionResetSilenceOffsetFromStartMilliseconds -19.7 `
    -CounterWindowStartAgeMilliseconds 9.56 -CounterWindowEndAgeMilliseconds 61.93 `
    -CaptureDurationMilliseconds 10040
$startupCounterCounterMismatch = Get-FirmwareStartupPrefillDisposition `
    -FullWindowFrames 960 -SteadyStateFrames 0 -PrefillWaitFrames 480 -HardUnderflowFrames 0 `
    -TargetFrames 960 -SessionResetSilenceFrames 480 -SessionResetSilenceEvents 1 `
    -PrefillWaitEvents 1 -SessionResetSilenceAtStart $true `
    -PrefillWaitOffsetFromStartMilliseconds 100 `
    -SessionResetSilenceOffsetFromStartMilliseconds -40 `
    -CounterWindowStartAgeMilliseconds 9.56 -CounterWindowEndAgeMilliseconds 61.93 `
    -CaptureDurationMilliseconds 10040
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
    $splitBoundaryResetPrefillAccepted.disposition -ne 'ACCEPTED-STARTUP-RESET-PREFILL' -or
    $splitBoundaryResetPrefillAccepted.expectedCounterWindowFrames -ne 480 -or
    $splitBoundaryResetPrefillAccepted.prefillIncludedInCounterWindow -ne $true -or
    $splitBoundaryResetPrefillAccepted.sessionResetSilenceIncludedInCounterWindow -ne $false -or
    $startupCounterBoundaryAmbiguous.disposition -ne 'INCONCLUSIVE' -or
    $startupCounterBoundaryMismatch.disposition -ne 'INCONCLUSIVE' -or
    $startupCounterCounterMismatch.disposition -ne 'FAIL' -or
    $startupCounterBoundaryMismatch.counterBoundaryGuardMilliseconds -ne 20 -or
    $startupCounterBoundaryMismatch.counterTimestampUncertainty -ne 'PROVISIONAL_NOT_HARD_BOUND' -or
    $lateResetFailed.disposition -ne 'FAIL' -or $repeatedResetFailed.disposition -ne 'FAIL') {
    throw 'Startup prefill/session-reset policy misclassified hard underflow, excess prefill, split sampling boundaries, late reset silence, repeated resets, steady-state silence, or inconsistent counters.'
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

$freshFirstWindowTone = [pscustomobject]@{
    outcome = 'PASS'; firstCaptureFrames = 960; firstCaptureWindowRms = 2300.0
    startupCaptureProbeFrames = 1440; startupCaptureFrames = 1440
    firstCaptureRequestedToneRms = 2295.0; medianToneWindowRms = 2300.0
    firstCapturedWindowFrames = 480; firstCapturedWindowRms = 2300.0; firstCapturedWindowMaximumAbsoluteSample = 3250; firstCapturedWindowRequestedToneRms = 2295.0
    secondCapturedWindowFrames = 480; secondCapturedWindowRms = 2300.0; secondCapturedWindowMaximumAbsoluteSample = 3250; secondCapturedWindowRequestedToneRms = 2295.0
    thirdCapturedWindowFrames = 480; thirdCapturedWindowRms = 2300.0; thirdCapturedWindowMaximumAbsoluteSample = 3250; thirdCapturedWindowRequestedToneRms = 2295.0
    attenuatedWindows = 0; attenuatedWindowRuns = @()
}
$freshFirstWindowVerdict = Get-ToneStartupDisposition -ToneAnalysis $freshFirstWindowTone
$firstCallbackSilenceTone = [pscustomobject]@{
    outcome = 'FAIL'; firstCaptureFrames = 960; firstCaptureWindowRms = 1626.0
    startupCaptureProbeFrames = 1440; startupCaptureFrames = 1440
    firstCaptureRequestedToneRms = 1626.0; medianToneWindowRms = 2300.0
    firstCapturedWindowFrames = 480; firstCapturedWindowRms = 0.0; firstCapturedWindowMaximumAbsoluteSample = 0; firstCapturedWindowRequestedToneRms = 0.0
    secondCapturedWindowFrames = 480; secondCapturedWindowRms = 2300.0; secondCapturedWindowMaximumAbsoluteSample = 3250; secondCapturedWindowRequestedToneRms = 2295.0
    thirdCapturedWindowFrames = 480; thirdCapturedWindowRms = 2300.0; thirdCapturedWindowMaximumAbsoluteSample = 3250; thirdCapturedWindowRequestedToneRms = 2295.0
    attenuatedWindows = 1
    attenuatedWindowRuns = @([pscustomobject]@{ startFrame = 0; endFrameExclusive = 960; windowCount = 1; minimumRms = 1626.0 })
}
$firstCaptureSilenceVerdict = Get-ToneStartupDisposition -ToneAnalysis $firstCallbackSilenceTone `
    -SteadyToneAnalysis ([pscustomobject]@{ outcome = 'PASS' }) -AllowInitialSilenceFrames 480
$firstCaptureSilenceWithoutAllowance = Get-ToneStartupDisposition -ToneAnalysis $firstCallbackSilenceTone
$firstCaptureSilenceSteadyFailure = Get-ToneStartupDisposition -ToneAnalysis $firstCallbackSilenceTone `
    -SteadyToneAnalysis ([pscustomobject]@{ outcome = 'FAIL' }) -AllowInitialSilenceFrames 480
$twoCallbackSilenceTone = [pscustomobject]@{
    outcome = 'FAIL'; firstCaptureFrames = 960; firstCaptureWindowRms = 0.0
    startupCaptureProbeFrames = 1440; startupCaptureFrames = 1440
    firstCaptureRequestedToneRms = 0.0; medianToneWindowRms = 2300.0
    firstCapturedWindowFrames = 480; firstCapturedWindowRms = 0.0; firstCapturedWindowMaximumAbsoluteSample = 0; firstCapturedWindowRequestedToneRms = 0.0
    secondCapturedWindowFrames = 480; secondCapturedWindowRms = 0.0; secondCapturedWindowMaximumAbsoluteSample = 0; secondCapturedWindowRequestedToneRms = 0.0
    thirdCapturedWindowFrames = 480; thirdCapturedWindowRms = 2300.0; thirdCapturedWindowMaximumAbsoluteSample = 3250; thirdCapturedWindowRequestedToneRms = 2295.0
    attenuatedWindows = 1
    attenuatedWindowRuns = @([pscustomobject]@{ startFrame = 0; endFrameExclusive = 960; windowCount = 1; minimumRms = 0.0 })
}
$twoCaptureSlicesSilenceVerdict = Get-ToneStartupDisposition -ToneAnalysis $twoCallbackSilenceTone `
    -SteadyToneAnalysis ([pscustomobject]@{ outcome = 'PASS' }) -AllowInitialSilenceFrames 480
$twoCaptureSlicesSteadyFailure = Get-ToneStartupDisposition -ToneAnalysis $twoCallbackSilenceTone `
    -SteadyToneAnalysis ([pscustomobject]@{ outcome = 'FAIL' }) -AllowInitialSilenceFrames 480
$staleFirstWindowTone = [pscustomobject]@{
    outcome = 'PASS'; firstCaptureFrames = 960; firstCaptureWindowRms = 2300.0
    startupCaptureProbeFrames = 1440; startupCaptureFrames = 1440
    firstCaptureRequestedToneRms = 150.0; medianToneWindowRms = 2300.0
    firstCapturedWindowFrames = 480; firstCapturedWindowRms = 2300.0; firstCapturedWindowMaximumAbsoluteSample = 3250; firstCapturedWindowRequestedToneRms = 150.0
    secondCapturedWindowFrames = 480; secondCapturedWindowRms = 2300.0; secondCapturedWindowMaximumAbsoluteSample = 3250; secondCapturedWindowRequestedToneRms = 2295.0
    thirdCapturedWindowFrames = 480; thirdCapturedWindowRms = 2300.0; thirdCapturedWindowMaximumAbsoluteSample = 3250; thirdCapturedWindowRequestedToneRms = 2295.0
    attenuatedWindows = 0; attenuatedWindowRuns = @()
}
$staleFirstWindowVerdict = Get-ToneStartupDisposition -ToneAnalysis $staleFirstWindowTone `
    -SteadyToneAnalysis ([pscustomobject]@{ outcome = 'PASS' }) -AllowInitialSilenceFrames 480
$nonzeroFirstCaptureTone = $firstCallbackSilenceTone.PSObject.Copy()
$nonzeroFirstCaptureTone.firstCapturedWindowMaximumAbsoluteSample = 1
$nonzeroFirstCaptureVerdict = Get-ToneStartupDisposition -ToneAnalysis $nonzeroFirstCaptureTone `
    -SteadyToneAnalysis ([pscustomobject]@{ outcome = 'PASS' }) -AllowInitialSilenceFrames 480
if ($freshFirstWindowVerdict.disposition -ne 'PASS-FIRST-WINDOW-CURRENT-TONE' -or
    $firstCaptureSilenceVerdict.disposition -ne 'PASS-WITH-FIRST-10MS-CAPTURE-SILENCE-EXCEPTION' -or
    $firstCaptureSilenceWithoutAllowance.disposition -ne 'FAIL' -or
    $firstCaptureSilenceSteadyFailure.disposition -ne 'FAIL' -or
    $twoCaptureSlicesSilenceVerdict.disposition -ne 'FAIL' -or
    $twoCaptureSlicesSteadyFailure.disposition -ne 'FAIL' -or
    $staleFirstWindowVerdict.disposition -ne 'FAIL' -or
    $nonzeroFirstCaptureVerdict.disposition -ne 'FAIL') {
    throw 'Startup qualification accepted stale prior-session tone, nonzero initial samples, failed steady audio, or more than one silent 10 ms startup slice.'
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

$trimStartupRows = @(
    [ordered]@{ eventType='audio_startup_diagnostics_state'; observedUtc=$sampleStart; elapsedSeconds=0.9; role='sink'; reportVersion=3; uptimeMs=900; prefillWaitFrames=0; prefillWaitEvents=0; hardUnderflowFrames=0; hardUnderflowEvents=0; sessionResetSilenceFrames=0; sessionResetSilenceEvents=0; lastSessionResetSilenceUptimeMs=0; targetFrames=960; callbackFrames=480; streamActive=$false; asrcPrimed=$false; streamStartAvailableFrames=0; streamStartCorrectionPpm=0; streamPrefillTrimmedFrames=0 },
    [ordered]@{ eventType='audio_startup_diagnostics_state'; observedUtc=$sampleMiddle; elapsedSeconds=1.2; role='sink'; reportVersion=3; uptimeMs=1200; prefillWaitFrames=0; prefillWaitEvents=0; hardUnderflowFrames=0; hardUnderflowEvents=0; sessionResetSilenceFrames=0; sessionResetSilenceEvents=0; lastSessionResetSilenceUptimeMs=0; targetFrames=960; callbackFrames=480; streamActive=$true; asrcPrimed=$true; streamStartAvailableFrames=960; streamStartCorrectionPpm=-125; streamPrefillTrimmedFrames=1920 },
    [ordered]@{ eventType='audio_startup_diagnostics_state'; observedUtc=$sampleEnd; elapsedSeconds=1.6; role='sink'; reportVersion=3; uptimeMs=1600; prefillWaitFrames=0; prefillWaitEvents=0; hardUnderflowFrames=0; hardUnderflowEvents=0; sessionResetSilenceFrames=0; sessionResetSilenceEvents=0; lastSessionResetSilenceUptimeMs=0; targetFrames=960; callbackFrames=480; streamActive=$true; asrcPrimed=$true; streamStartAvailableFrames=960; streamStartCorrectionPpm=-125; streamPrefillTrimmedFrames=1920 }
)
$trimStartupLog = Join-Path $scratch 'trim-startup-diagnostics.jsonl'
[IO.File]::WriteAllLines($trimStartupLog, @($trimStartupRows | ForEach-Object { $_ | ConvertTo-Json -Compress }))
$trimStartupWindow = Get-AudioStartupDiagnosticsWindow -LogPath $trimStartupLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.400Z'))
$shortPrefillRows = @($trimStartupRows | ForEach-Object { [ordered]@{} + $_ })
$shortPrefillRows[1].streamStartAvailableFrames = 480
$shortPrefillRows[2].streamStartAvailableFrames = 480
$shortPrefillLog = Join-Path $scratch 'short-prefill-startup-diagnostics.jsonl'
[IO.File]::WriteAllLines($shortPrefillLog, @($shortPrefillRows | ForEach-Object { $_ | ConvertTo-Json -Compress }))
$shortPrefillWindow = Get-AudioStartupDiagnosticsWindow -LogPath $shortPrefillLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.400Z'))
$unprimedRows = @($trimStartupRows | ForEach-Object { [ordered]@{} + $_ })
$unprimedRows[1].asrcPrimed = $false
$unprimedRows[2].asrcPrimed = $false
$unprimedLog = Join-Path $scratch 'unprimed-startup-diagnostics.jsonl'
[IO.File]::WriteAllLines($unprimedLog, @($unprimedRows | ForEach-Object { $_ | ConvertTo-Json -Compress }))
$unprimedWindow = Get-AudioStartupDiagnosticsWindow -LogPath $unprimedLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.400Z'))
if ($trimStartupWindow.outcome -ne 'PASS' -or
    $trimStartupWindow.reportVersion -ne 3 -or
    $trimStartupWindow.streamStartTelemetry.outcome -ne 'PASS' -or
    $trimStartupWindow.streamStartTelemetry.firstReadAvailableFrames -ne 960 -or
    $trimStartupWindow.streamStartTelemetry.firstReadCorrectionPpm -ne -125 -or
    $trimStartupWindow.streamStartTelemetry.trimmedFramesDelta -ne 1920 -or
    $shortPrefillWindow.outcome -ne 'FAIL' -or
    $shortPrefillWindow.streamStartTelemetry.outcome -ne 'FAIL' -or
    $unprimedWindow.outcome -ne 'INCONCLUSIVE' -or
    $unprimedWindow.streamStartTelemetry.outcome -ne 'INCONCLUSIVE') {
    throw 'R24 audio-startup v3 telemetry did not enforce the first primed read, retain trim/correction values, or reject missing/short prefill evidence.'
}

$generationStartupRows = @(
    [ordered]@{ eventType='audio_startup_diagnostics_state'; observedUtc=$sampleStart; elapsedSeconds=0.9; role='sink'; reportVersion=4; uptimeMs=900; prefillWaitFrames=0; prefillWaitEvents=0; hardUnderflowFrames=0; hardUnderflowEvents=0; sessionResetSilenceFrames=0; sessionResetSilenceEvents=0; lastSessionResetSilenceUptimeMs=0; targetFrames=960; callbackFrames=480; streamActive=$false; asrcPrimed=$false; streamStartAvailableFrames=960; streamStartCorrectionPpm=0; streamPrefillTrimmedFrames=0; streamStartGeneration=5 },
    [ordered]@{ eventType='audio_startup_diagnostics_state'; observedUtc=$sampleMiddle; elapsedSeconds=1.2; role='sink'; reportVersion=4; uptimeMs=1200; prefillWaitFrames=480; prefillWaitEvents=1; hardUnderflowFrames=0; hardUnderflowEvents=0; sessionResetSilenceFrames=0; sessionResetSilenceEvents=0; lastSessionResetSilenceUptimeMs=0; targetFrames=960; callbackFrames=480; streamActive=$true; asrcPrimed=$true; streamStartAvailableFrames=960; streamStartCorrectionPpm=-125; streamPrefillTrimmedFrames=1920; streamStartGeneration=6 },
    [ordered]@{ eventType='audio_startup_diagnostics_state'; observedUtc=$sampleEnd; elapsedSeconds=1.6; role='sink'; reportVersion=4; uptimeMs=1600; prefillWaitFrames=480; prefillWaitEvents=1; hardUnderflowFrames=0; hardUnderflowEvents=0; sessionResetSilenceFrames=0; sessionResetSilenceEvents=0; lastSessionResetSilenceUptimeMs=0; targetFrames=960; callbackFrames=480; streamActive=$true; asrcPrimed=$true; streamStartAvailableFrames=960; streamStartCorrectionPpm=-125; streamPrefillTrimmedFrames=1920; streamStartGeneration=6 }
)
$generationStartupLog = Join-Path $scratch 'generation-startup-diagnostics.jsonl'
[IO.File]::WriteAllLines($generationStartupLog, @($generationStartupRows | ForEach-Object { $_ | ConvertTo-Json -Compress }))
$generationStartupWindow = Get-AudioStartupDiagnosticsWindow -LogPath $generationStartupLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.400Z'))
$staleGenerationRows = @($generationStartupRows | ForEach-Object { [ordered]@{} + $_ })
$staleGenerationRows[1].streamStartGeneration = 5
$staleGenerationRows[2].streamStartGeneration = 5
$staleGenerationLog = Join-Path $scratch 'stale-generation-startup-diagnostics.jsonl'
[IO.File]::WriteAllLines($staleGenerationLog, @($staleGenerationRows | ForEach-Object { $_ | ConvertTo-Json -Compress }))
$staleGenerationWindow = Get-AudioStartupDiagnosticsWindow -LogPath $staleGenerationLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.400Z'))
$changedGenerationRows = @($generationStartupRows | ForEach-Object { [ordered]@{} + $_ })
$changedGenerationRows[2].streamStartGeneration = 7
$changedGenerationLog = Join-Path $scratch 'changed-generation-startup-diagnostics.jsonl'
[IO.File]::WriteAllLines($changedGenerationLog, @($changedGenerationRows | ForEach-Object { $_ | ConvertTo-Json -Compress }))
$changedGenerationWindow = Get-AudioStartupDiagnosticsWindow -LogPath $changedGenerationLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.400Z'))
$missingGenerationRows = @($generationStartupRows | ForEach-Object { [ordered]@{} + $_ })
$missingGenerationRows[0].streamStartGeneration = $null
$missingGenerationLog = Join-Path $scratch 'missing-generation-startup-diagnostics.jsonl'
[IO.File]::WriteAllLines($missingGenerationLog, @($missingGenerationRows | ForEach-Object { $_ | ConvertTo-Json -Compress }))
$missingGenerationWindow = Get-AudioStartupDiagnosticsWindow -LogPath $missingGenerationLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.400Z'))
$shortGenerationRows = @($generationStartupRows | ForEach-Object { [ordered]@{} + $_ })
$shortGenerationRows[1].streamStartAvailableFrames = 720
$shortGenerationRows[2].streamStartAvailableFrames = 720
$shortGenerationLog = Join-Path $scratch 'short-generation-startup-diagnostics.jsonl'
[IO.File]::WriteAllLines($shortGenerationLog, @($shortGenerationRows | ForEach-Object { $_ | ConvertTo-Json -Compress }))
$shortGenerationWindow = Get-AudioStartupDiagnosticsWindow -LogPath $shortGenerationLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.400Z'))
$multipleTransitionRows = @($generationStartupRows | ForEach-Object { [ordered]@{} + $_ })
$multipleTransitionRows[1].streamStartGeneration = 7
$multipleTransitionRows[2].streamStartGeneration = 7
$multipleTransitionLog = Join-Path $scratch 'multiple-transition-startup-diagnostics.jsonl'
[IO.File]::WriteAllLines($multipleTransitionLog, @($multipleTransitionRows | ForEach-Object { $_ | ConvertTo-Json -Compress }))
$multipleTransitionWindow = Get-AudioStartupDiagnosticsWindow -LogPath $multipleTransitionLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.400Z'))
$shortMultipleTransitionRows = @($multipleTransitionRows | ForEach-Object { [ordered]@{} + $_ })
$shortMultipleTransitionRows[1].streamStartAvailableFrames = 720
$shortMultipleTransitionRows[2].streamStartAvailableFrames = 720
$shortMultipleTransitionLog = Join-Path $scratch 'short-multiple-transition-startup-diagnostics.jsonl'
[IO.File]::WriteAllLines($shortMultipleTransitionLog, @($shortMultipleTransitionRows | ForEach-Object { $_ | ConvertTo-Json -Compress }))
$shortMultipleTransitionWindow = Get-AudioStartupDiagnosticsWindow -LogPath $shortMultipleTransitionLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.400Z'))
$wrappedGenerationRows = @($generationStartupRows | ForEach-Object { [ordered]@{} + $_ })
$wrappedGenerationRows[0].streamStartGeneration = 16383
$wrappedGenerationRows[1].streamStartGeneration = 1
$wrappedGenerationRows[2].streamStartGeneration = 1
$wrappedGenerationLog = Join-Path $scratch 'wrapped-generation-startup-diagnostics.jsonl'
[IO.File]::WriteAllLines($wrappedGenerationLog, @($wrappedGenerationRows | ForEach-Object { $_ | ConvertTo-Json -Compress }))
$wrappedGenerationWindow = Get-AudioStartupDiagnosticsWindow -LogPath $wrappedGenerationLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.400Z'))
$unadvancedGenerationRows = @($generationStartupRows | ForEach-Object { [ordered]@{} + $_ })
$unadvancedGenerationRows[0].streamStartGeneration = 0
$unadvancedGenerationRows[1].streamStartGeneration = 0
$unadvancedGenerationRows[2].streamStartGeneration = 0
$unadvancedGenerationLog = Join-Path $scratch 'unadvanced-generation-startup-diagnostics.jsonl'
[IO.File]::WriteAllLines($unadvancedGenerationLog, @($unadvancedGenerationRows | ForEach-Object { $_ | ConvertTo-Json -Compress }))
$unadvancedGenerationWindow = Get-AudioStartupDiagnosticsWindow -LogPath $unadvancedGenerationLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.400Z'))
$unprimedGenerationRows = @($generationStartupRows | ForEach-Object { [ordered]@{} + $_ })
$unprimedGenerationRows[1].asrcPrimed = $false
$unprimedGenerationRows[2].asrcPrimed = $false
$unprimedGenerationLog = Join-Path $scratch 'unprimed-generation-startup-diagnostics.jsonl'
[IO.File]::WriteAllLines($unprimedGenerationLog, @($unprimedGenerationRows | ForEach-Object { $_ | ConvertTo-Json -Compress }))
$unprimedGenerationWindow = Get-AudioStartupDiagnosticsWindow -LogPath $unprimedGenerationLog `
    -StartUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.000Z')) `
    -EndUtc ([DateTimeOffset]::Parse('2026-01-01T00:00:01.400Z'))
if ($generationStartupWindow.outcome -ne 'PASS' -or
    $generationStartupWindow.reportVersion -ne 4 -or
    $generationStartupWindow.streamStartTelemetry.baselineStreamStartGeneration -ne 5 -or
    $generationStartupWindow.streamStartTelemetry.streamStartGeneration -ne 6 -or
    $generationStartupWindow.streamStartTelemetry.generationAdvance -ne 1 -or
    !$generationStartupWindow.streamStartTelemetry.generationValidated -or
    $staleGenerationWindow.outcome -ne 'FAIL' -or
    $changedGenerationWindow.outcome -ne 'FAIL' -or
    $missingGenerationWindow.outcome -ne 'INCONCLUSIVE' -or
    $shortGenerationWindow.outcome -ne 'FAIL' -or
    $shortGenerationWindow.streamStartTelemetry.reasons -notcontains 'first_read_available_frames_below_target' -or
    $multipleTransitionWindow.outcome -ne 'PASS' -or
    $multipleTransitionWindow.streamStartTelemetry.generationAdvance -ne 2 -or
    $shortMultipleTransitionWindow.outcome -ne 'FAIL' -or
    $shortMultipleTransitionWindow.streamStartTelemetry.generationAdvance -ne 2 -or
    $shortMultipleTransitionWindow.streamStartTelemetry.reasons -notcontains 'first_read_available_frames_below_target' -or
    $wrappedGenerationWindow.outcome -ne 'PASS' -or
    $wrappedGenerationWindow.streamStartTelemetry.generationAdvance -ne 2 -or
    $unadvancedGenerationWindow.outcome -ne 'FAIL' -or
    $unprimedGenerationWindow.outcome -ne 'INCONCLUSIVE') {
    throw 'R25 audio-startup v4 telemetry did not validate forward generation tokens, wraps, stability, or occupancy.'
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
if ($tone.outcome -ne 'PASS' -or $tone.firstCaptureFrames -ne 960 -or
    $tone.firstCaptureWindowRms -lt 50 -or $tone.firstCaptureRequestedToneRms -lt ($tone.firstCaptureWindowRms * 0.92) -or
    @($tone.toneFrequencyWindows).Count -ne 20 -or
    $tone.toneFrequencyWindows[0].startFrame -ne 0 -or
    $tone.toneFrequencyWindows[-1].endFrameExclusive -ne 240000 -or
    $tone.toneFrequencyWindowOutlierThresholdHz -ne 1.5) {
    throw 'Generated tone did not pass full-recording and first-capture tone checks.'
}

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
$firstSliceSilenceBytes = [byte[]]$toneBytes.Clone()
[Array]::Clear($firstSliceSilenceBytes, $dataOffset, 480 * 4)
$firstSliceSilenceWav = Join-Path $scratch 'first-10ms-capture-slice-silence.wav'
[IO.File]::WriteAllBytes($firstSliceSilenceWav, $firstSliceSilenceBytes)
$firstSliceSilence = Invoke-JsonTool $player @('--analyze-tone', '--wav', $firstSliceSilenceWav, '--frequency', '997') 4
$firstSliceSilenceSteady = Invoke-JsonTool $player @('--analyze-tone', '--wav', $firstSliceSilenceWav, '--frequency', '997', '--skip-seconds', '0.01')
$firstSliceSilenceVerdict = Get-ToneStartupDisposition -ToneAnalysis $firstSliceSilence `
    -SteadyToneAnalysis $firstSliceSilenceSteady -AllowInitialSilenceFrames 480
if ($firstSliceSilence.firstCapturedWindowMaximumAbsoluteSample -ne 0 -or
    $firstSliceSilence.secondCapturedWindowRequestedToneRms -lt ($firstSliceSilence.medianToneWindowRms * 0.92) -or
    $firstSliceSilenceSteady.outcome -ne 'PASS' -or
    $firstSliceSilenceVerdict.disposition -ne 'PASS-WITH-FIRST-10MS-CAPTURE-SILENCE-EXCEPTION') {
    throw 'One exactly silent 10 ms captured slice was not kept distinct from the current second slice and steady audio.'
}
$twoSliceSilenceBytes = [byte[]]$toneBytes.Clone()
[Array]::Clear($twoSliceSilenceBytes, $dataOffset, 960 * 4)
$twoSliceSilenceWav = Join-Path $scratch 'first-20ms-capture-silence.wav'
[IO.File]::WriteAllBytes($twoSliceSilenceWav, $twoSliceSilenceBytes)
$twoSliceSilence = Invoke-JsonTool $player @('--analyze-tone', '--wav', $twoSliceSilenceWav, '--frequency', '997') 4
$twoSliceSteady10ms = Invoke-JsonTool $player @('--analyze-tone', '--wav', $twoSliceSilenceWav, '--frequency', '997', '--skip-seconds', '0.01') 4
$twoSliceSteady20ms = Invoke-JsonTool $player @('--analyze-tone', '--wav', $twoSliceSilenceWav, '--frequency', '997', '--skip-seconds', '0.02')
$twoSliceSilenceVerdict = Get-ToneStartupDisposition -ToneAnalysis $twoSliceSilence `
    -SteadyToneAnalysis $twoSliceSteady10ms -AllowInitialSilenceFrames 480
$tooLongStartupExceptionVerdict = Get-ToneStartupDisposition -ToneAnalysis $twoSliceSilence `
    -SteadyToneAnalysis $twoSliceSteady20ms -AllowInitialSilenceFrames 480
if ($twoSliceSteady10ms.outcome -ne 'FAIL' -or $twoSliceSteady20ms.outcome -ne 'PASS' -or
    $twoSliceSilenceVerdict.disposition -ne 'FAIL' -or $tooLongStartupExceptionVerdict.disposition -ne 'FAIL') {
    throw 'Two silent 10 ms captured slices were incorrectly excused by the single-slice startup policy.'
}
$twoSliceSilenceLaterGapBytes = [byte[]]$twoSliceSilenceBytes.Clone()
[Array]::Clear($twoSliceSilenceLaterGapBytes, $dataOffset + (2 * 48000 * 4), 240 * 4)
$twoSliceSilenceLaterGapWav = Join-Path $scratch 'startup-silence-plus-later-gap.wav'
[IO.File]::WriteAllBytes($twoSliceSilenceLaterGapWav, $twoSliceSilenceLaterGapBytes)
$twoSliceSilenceLaterGap = Invoke-JsonTool $player @('--analyze-tone', '--wav', $twoSliceSilenceLaterGapWav, '--frequency', '997') 4
$twoSliceSilenceLaterGapSteady = Invoke-JsonTool $player @('--analyze-tone', '--wav', $twoSliceSilenceLaterGapWav, '--frequency', '997', '--skip-seconds', '0.02') 4
$twoSliceSilenceLaterGapVerdict = Get-ToneStartupDisposition -ToneAnalysis $twoSliceSilenceLaterGap `
    -SteadyToneAnalysis $twoSliceSilenceLaterGapSteady -AllowInitialSilenceFrames 480
if ($twoSliceSilenceLaterGapVerdict.disposition -ne 'FAIL') {
    throw 'A later discontinuity was hidden by the declared startup silence exception.'
}
$staleFirstBlockSource = Join-Path $scratch 'stale-prior-tone.wav'
Invoke-JsonTool $player @('--generate-tone', '--wav', $staleFirstBlockSource, '--seconds', '5', '--frequency', '701', '--amplitude', '0.1') | Out-Null
$staleSourceBytes = [IO.File]::ReadAllBytes($staleFirstBlockSource)
$staleSourceDataOffset = Get-WavPcmDataOffset $staleSourceBytes
$staleFirstBlockBytes = [byte[]]$toneBytes.Clone()
[Array]::Copy($staleSourceBytes, $staleSourceDataOffset, $staleFirstBlockBytes, $dataOffset, 480 * 4)
$staleFirstBlockWav = Join-Path $scratch 'stale-first-block.wav'
[IO.File]::WriteAllBytes($staleFirstBlockWav, $staleFirstBlockBytes)
$staleFirstBlock = Invoke-JsonTool $player @('--analyze-tone', '--wav', $staleFirstBlockWav, '--frequency', '997')
$staleFirstBlockSteady = Invoke-JsonTool $player @('--analyze-tone', '--wav', $staleFirstBlockWav, '--frequency', '997', '--skip-seconds', '0.01')
$staleFirstBlockVerdict = Get-ToneStartupDisposition -ToneAnalysis $staleFirstBlock `
    -SteadyToneAnalysis $staleFirstBlockSteady -AllowInitialSilenceFrames 480
if ($staleFirstBlock.outcome -ne 'PASS' -or $staleFirstBlock.firstCaptureWindowRms -lt 50 -or
    $staleFirstBlock.firstCaptureRequestedToneRms -ge ($staleFirstBlock.firstCaptureWindowRms * 0.92) -or
    $staleFirstBlockSteady.outcome -ne 'PASS' -or
    $staleFirstBlockVerdict.disposition -ne 'FAIL') {
    throw 'A previous-session tone in the first captured interval was not rejected.'
}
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

& python -m unittest discover -s $sharedToneTests -p 'test_analyze_asrc_frequency.py' -v
if ($LASTEXITCODE -ne 0) { throw 'The ASRC frequency-correlation analyzer offline tests failed.' }

$hidChecks = Invoke-JsonTool $player @('--hid-self-check')
if ($hidChecks.outcome -ne 'PASS' -or ($hidChecks.acceptedVersions -join ',') -ne '1,2' -or
    !$hidChecks.unsupportedVersionRejected -or !$hidChecks.wrongReportIdRejected -or
    !$hidChecks.missingReportsFail -or !$hidChecks.timeoutsFail -or
    !$hidChecks.timestampedTimeoutEventsChecked -or !$hidChecks.readRecoveryEventsChecked -or !$hidChecks.sequenceGapsFail -or
    !$hidChecks.featureReportParserChecked -or !$hidChecks.featureCapabilitySelectionChecked -or !$hidChecks.pnpInstanceMatchingChecked -or
    !$hidChecks.wifiDiagnosticsFeatureFieldsChecked -or !$hidChecks.wifiIdentifierPseudonymizationChecked -or
    !$hidChecks.wifiFeatureReport4CapabilityChecked -or !$hidChecks.wifiFeatureOutcomeGatingChecked -or
    !$hidChecks.audioDiagnosticsFeatureFieldsChecked -or !$hidChecks.audioStartupClassificationFeatureFieldsChecked -or
    !$hidChecks.usbTransportDiagnosticsFeatureFieldsChecked -or
    !$hidChecks.usbTransportDiagnosticsOutcomeClassificationChecked -or
    !$hidChecks.usbTransportDiagnosticsCounterWraparoundChecked -or
    !$hidChecks.timestampedCounterWindowWraparoundChecked -or !$hidChecks.missingCounterWindowBoundaryInconclusive -or
    !$hidChecks.statusSequenceGapInWindowInconclusive) {
    throw 'HID status and versioned audio-startup Feature report parsing self-check failed.'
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
    r25GenerationTelemetryChecked = $true
    r26UsbTransportDiagnostics = @{
        featureFieldsChecked = $hidChecks.usbTransportDiagnosticsFeatureFieldsChecked
        outcomeClassificationChecked = $hidChecks.usbTransportDiagnosticsOutcomeClassificationChecked
        counterWraparoundChecked = $hidChecks.usbTransportDiagnosticsCounterWraparoundChecked
    }
    checks = @('app-only installer, paired idle capture, both lifecycle series, startup qualification policy and physical trial PowerShell syntax', 'trial runner waits for a pre-Start Sink report-6 sample; the offline handshake test reads a flushed row while its FileShare.Read writer remains open, verifies report-version/role selection, and preserves a missing sample as inconclusive', 'startup-only WASAPI discontinuity allowance rejects later, repeated and position-gapped events', 'ASRC prefill and reset-silence counters are reconciled against their timestamped HID counter window; ambiguous boundaries remain inconclusive with a provisional 20 ms guard', 'R24 v3 startup telemetry requires an active, primed first-read sample, preserves trim/correction fields, rejects below-target occupancy and marks missing evidence inconclusive', 'R25 v4 accepts a modulo-16384 generation advance of one or more activations, reports the actual delta, rejects stale or changing tokens, handles wraparound, and independently rejects first-read occupancy below 960 frames', 'first 30 ms is measured as three 10 ms captured time slices; the exception permits only one exactly zero first slice followed by current tone, and rejects two silent slices', 'stale prior-session tone, nonzero near-silence, failed steady audio, and later dropouts are rejected even when startup allowance is enabled', 'source/sink Wi-Fi identity and UDP tuple correlation PASS/FAIL/INCONCLUSIVE cases', 'sequence generator/oracle', 'frequency-tracking windowed tone analyzer', 'combined source/sink ASRC correction and PCM tone-frequency analyzer', 'wrong-frequency rejection', 'slow clock-rate drift acceptance', 'slow ±1 Hz sweep tracking', 'startup exclusion receipt', 'silence rejection', '5ms gap rejection and timestamped attenuation interval', 'WASAPI capture self-check', 'shared float/PCM16 tone analysis, silence and wrong-frequency rejection', 'HID status framing, versioned feature reports, and strict missing/timeout/gap verdicts', 'HID timestamped timeout and recovery event records', 'USB/HID and Wi-Fi socket Feature report parsers plus unique-capability selection', 'PnP instance matching selects the HID interface associated with the selected audio endpoint', 'timestamped in-window firmware counter deltas with wraparound', 'missing counter-window boundaries are inconclusive', 'HID report gaps inside the counter window are inconclusive')
    preStartFeatureHandshakeChecked = $true
    sequenceFrames = $sequence.result.validSequenceFrames
    gapWindowsRejected = $gap.attenuatedWindows
    scratchDirectory = $scratch
} | ConvertTo-Json -Depth 5

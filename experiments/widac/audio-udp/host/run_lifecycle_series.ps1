param(
    [Parameter(Mandatory = $true)][string]$SourceDeviceId,
    [Parameter(Mandatory = $true)][string]$SinkDeviceId,
    [Parameter(Mandatory = $true)][string]$SourceFirmwareSha256,
    [Parameter(Mandatory = $true)][string]$SinkFirmwareSha256,
    [Parameter(Mandatory = $true)][string]$EvidenceRoot,
    [ValidateRange(1, 100)][int]$Cycles = 20,
    [ValidateRange(10, 1800)][int]$Seconds = 10,
    [ValidateRange(3, 250)][int]$BufferMs = 40,
    [ValidateRange(100, 6000)][int]$FirstToneFrequency = 701,
    [ValidateRange(1, 500)][int]$ToneFrequencyStep = 137
)

$ErrorActionPreference = 'Stop'
$runner = Join-Path $PSScriptRoot 'run_trial.ps1'
$shell = (Get-Process -Id $PID).Path
$EvidenceRoot = [IO.Path]::GetFullPath($EvidenceRoot)
if ($SourceFirmwareSha256 -notmatch '^[0-9a-fA-F]{64}$' -or $SinkFirmwareSha256 -notmatch '^[0-9a-fA-F]{64}$') {
    throw 'SourceFirmwareSha256 and SinkFirmwareSha256 must be exact 64-digit SHA-256 values.'
}
if (Test-Path -LiteralPath $EvidenceRoot) {
    throw "EvidenceRoot already exists; choose a new directory to preserve earlier trials: $EvidenceRoot"
}
New-Item -ItemType Directory -Path $EvidenceRoot | Out-Null

$seriesStartedUtc = (Get-Date).ToUniversalTime().ToString('o')
$trials = [System.Collections.Generic.List[object]]::new()
for ($index = 0; $index -lt $Cycles; $index++) {
    $frequency = $FirstToneFrequency + ($index * $ToneFrequencyStep)
    if ($frequency -gt 6000) { throw "Tone schedule exceeds the supported 6 kHz limit at cycle $($index + 1)." }
    $cycleName = 'cycle-{0:D2}-tone-{1}Hz' -f ($index + 1), $frequency
    $trialDirectory = Join-Path $EvidenceRoot $cycleName
    New-Item -ItemType Directory -Path $trialDirectory | Out-Null
    $stdoutPath = Join-Path $trialDirectory 'runner.stdout.txt'
    $stderrPath = Join-Path $trialDirectory 'runner.stderr.txt'
    $arguments = @(
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', ('"{0}"' -f $runner),
        '-SourceDeviceId', ('"{0}"' -f $SourceDeviceId),
        '-SinkDeviceId', ('"{0}"' -f $SinkDeviceId),
        '-Seconds', "$Seconds", '-BufferMs', "$BufferMs",
        '-Amplitude', '0.1', '-ToneFrequency', "$frequency", '-ToneAnalysisSkipSeconds', '0',
        '-AllowInitialSilenceFrames', '480',
        '-RequireWifiDiagnostics', '-CaptureAudioDiagnostics',
        '-EvidenceDirectory', ('"{0}"' -f $trialDirectory)
    )
    Write-Output "Starting lifecycle cycle $($index + 1)/$Cycles at $frequency Hz."
    $process = Start-Process -FilePath $shell -ArgumentList $arguments -PassThru -Wait -WindowStyle Hidden `
        -RedirectStandardOutput $stdoutPath -RedirectStandardError $stderrPath

    $receiptPath = Join-Path $trialDirectory 'trial-receipt.json'
    $receipt = $null
    if (Test-Path -LiteralPath $receiptPath) {
        try { $receipt = Get-Content -LiteralPath $receiptPath -Raw | ConvertFrom-Json } catch { }
    }
    $audioPathOutcome = if ($null -eq $receipt) {
        'NOT-RUN'
    } elseif ($receipt.hostContinuityClean -and $receipt.toneQualificationOutcome -eq 'PASS' -and
        $receipt.sourceCountersClean -and $receipt.sinkCountersClean -and
        $receipt.steadyStateAnalysis.outcome -eq 'PASS' -and $receipt.wifiDiagnosticsOutcome -eq 'PASS' -and
        $receipt.audioDiagnosticsOutcome -eq 'PASS' -and $receipt.audioStartupDiagnosticsOutcome -eq 'PASS') {
        'PASS'
    } elseif ($receipt.firmwareStartupEvents.sinkUsbUnderflow.disposition -eq 'INCONCLUSIVE' -or
        $receipt.wifiDiagnosticsOutcome -eq 'INCONCLUSIVE' -or
        $receipt.audioDiagnosticsOutcome -eq 'INCONCLUSIVE' -or
        $receipt.audioStartupDiagnosticsOutcome -eq 'INCONCLUSIVE') {
        'INCONCLUSIVE'
    } else {
        'FAIL'
    }
    $trials.Add([ordered]@{
        cycle = $index + 1
        expectedToneFrequencyHz = $frequency
        exitCode = $process.ExitCode
        outcome = if ($null -ne $receipt) { $receipt.outcome } else { 'NOT-RUN' }
        audioPathOutcome = $audioPathOutcome
        hostContinuityClean = if ($null -ne $receipt) { $receipt.hostContinuityClean } else { $null }
        hostCapturedFrames = if ($null -ne $receipt) { $receipt.hostCapturedFrames } else { $null }
        toneOutcome = if ($null -ne $receipt) { $receipt.toneQualificationOutcome } else { $null }
        toneRawOutcome = if ($null -ne $receipt) { $receipt.toneAnalysis.outcome } else { $null }
        toneStartupDisposition = if ($null -ne $receipt) { $receipt.toneStartupDisposition.disposition } else { $null }
        analyzedFrequencyHz = if ($null -ne $receipt) { $receipt.toneAnalysis.medianEstimatedFrequencyHz } else { $null }
        hostDevicePositionGapFrames = if ($null -ne $receipt) { $receipt.hostDevicePositionGapFrames } else { $null }
        hostDevicePositionOverlapFrames = if ($null -ne $receipt) { $receipt.hostDevicePositionOverlapFrames } else { $null }
        hostBufferErrors = if ($null -ne $receipt) { $receipt.hostBufferErrorCount } else { $null }
        hostEventTimeouts = if ($null -ne $receipt) { $receipt.hostEventTimeoutCount } else { $null }
        hostDeadlineMisses = if ($null -ne $receipt) { $receipt.hostServiceDeadlineMissCount } else { $null }
        sourceCountersClean = if ($null -ne $receipt) { $receipt.sourceCountersClean } else { $null }
        sinkPacketCountersClean = if ($null -ne $receipt) { $receipt.sinkPacketCountersClean } else { $null }
        sinkStartupDisposition = if ($null -ne $receipt) { $receipt.firmwareStartupEvents.sinkUsbUnderflow.disposition } else { $null }
        sinkUnderflowFrames = if ($null -ne $receipt) { $receipt.sinkHidCaptureWindow.counterDeltas.rxUsbUnderflow } else { $null }
        sinkSteadyStateUnderflowFrames = if ($null -ne $receipt) { $receipt.steadyStateAnalysis.sinkWindow.counterDeltas.rxUsbUnderflow } else { $null }
        wifiDiagnosticsOutcome = if ($null -ne $receipt) { $receipt.wifiDiagnosticsOutcome } else { $null }
        audioDiagnosticsOutcome = if ($null -ne $receipt) { $receipt.audioDiagnosticsOutcome } else { $null }
        hostPositionGapFrames = if ($null -ne $receipt) { $receipt.hostDevicePositionGapFrames } else { $null }
        evidenceDirectory = $cycleName
    })
    $latest = $trials[$trials.Count - 1]
    Write-Output "Cycle $($index + 1): overall=$($latest.outcome), audioPath=$($latest.audioPathOutcome), startup=$($latest.sinkStartupDisposition)."
}

$allPass = $trials.Count -eq $Cycles -and @($trials | Where-Object { $_.outcome -ne 'PASS' -or $_.audioPathOutcome -ne 'PASS' }).Count -eq 0
$anyFail = @($trials | Where-Object { $_.outcome -eq 'FAIL' -or $_.audioPathOutcome -eq 'FAIL' }).Count -gt 0
$anyNotRun = @($trials | Where-Object { $_.outcome -eq 'NOT-RUN' }).Count -gt 0
$audioPathSeriesPass = $trials.Count -eq $Cycles -and @($trials | Where-Object { $_.audioPathOutcome -ne 'PASS' }).Count -eq 0
$summary = [ordered]@{
    schema = 'widac-lifecycle-series-v1'
    outcome = if ($allPass) { 'PASS' } elseif ($anyFail) { 'FAIL' } elseif ($anyNotRun) { 'INCOMPLETE' } else { 'INCONCLUSIVE' }
    audioPathSeriesOutcome = if ($audioPathSeriesPass) { 'PASS' } elseif ($anyFail) { 'FAIL' } elseif ($anyNotRun) { 'INCOMPLETE' } else { 'INCONCLUSIVE' }
    evidenceClass = 'PHYSICAL-HOST-AND-FIRMWARE'
    startedUtc = $seriesStartedUtc
    completedUtc = (Get-Date).ToUniversalTime().ToString('o')
    cyclesRequested = $Cycles
    cyclesRecorded = $trials.Count
    durationSeconds = $Seconds
    bufferRequestMs = $BufferMs
    captureMode = 'WASAPI exclusive PCM16 stereo 48 kHz'
    toneAmplitudePeak = 0.1
    toneScheduleHz = @($trials | ForEach-Object { $_.expectedToneFrequencyHz })
    toneAnalysisSkipSeconds = 0
    sourceFirmwareSha256 = $SourceFirmwareSha256.ToLowerInvariant()
    sinkFirmwareSha256 = $SinkFirmwareSha256.ToLowerInvariant()
    endpointIdsOmitted = $true
    noComPortsUsed = $true
    startupPolicy = 'Report 6 class events are reconciled against the bounded Report 3 HID counter window using event uptime and the Report 3 start/end sample ages. Near-boundary ambiguity remains INCONCLUSIVE; raw counters and event times are retained per trial.'
    staleSessionCheck = 'Each cycle uses a unique known tone frequency; raw first-20-ms analysis is retained. At most one exactly zero 10 ms captured slice may use the explicit exception, and only if the next 10 ms slice contains the current tone and the analysis after 10 ms passes. These are captured time slices, not claimed USB packet or firmware callback boundaries.'
    trials = @($trials)
}
$summaryPath = Join-Path $EvidenceRoot 'series-summary.json'
$summary | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $summaryPath
Write-Output "Series summary: $summaryPath"
Write-Output "Series outcome: $($summary.outcome)"
if ($summary.outcome -ne 'PASS') { exit 4 }

param(
    [Parameter(Mandatory = $true)][string]$SourceDeviceId,
    [Parameter(Mandatory = $true)][string]$SinkDeviceId,
    [Parameter(Mandatory = $true)][string]$SourceFirmwareSha256,
    [Parameter(Mandatory = $true)][string]$SinkFirmwareSha256,
    [Parameter(Mandatory = $true)][string]$EvidenceRoot,
    [ValidateRange(1, 50)][int]$Cycles = 10,
    [ValidateRange(10, 600)][int]$Seconds = 10,
    [ValidateRange(3, 250)][int]$BufferMs = 40,
    [ValidateRange(100, 6000)][int]$ToneFrequency = 997,
    [switch]$CaptureUsbTransportDiagnostics,
    [switch]$CaptureUnderflowTrace,
    [ValidateSet(960, 1200, 1440)][int]$ExpectedTargetFrames = 960
)

$ErrorActionPreference = 'Stop'
$EvidenceRoot = [IO.Path]::GetFullPath($EvidenceRoot)
if ($SourceFirmwareSha256 -notmatch '^[0-9a-fA-F]{64}$' -or $SinkFirmwareSha256 -notmatch '^[0-9a-fA-F]{64}$') {
    throw 'SourceFirmwareSha256 and SinkFirmwareSha256 must be exact 64-digit SHA-256 values.'
}
if (Test-Path -LiteralPath $EvidenceRoot) {
    throw "EvidenceRoot already exists; choose a new directory to preserve earlier trials: $EvidenceRoot"
}

$player = Join-Path $PSScriptRoot 'bin\Release\net8.0-windows\WiDACHost.dll'
$runner = Join-Path $PSScriptRoot 'run_trial.ps1'
if (!(Test-Path -LiteralPath $player) -or !(Test-Path -LiteralPath $runner)) {
    throw 'Build WiDACHost and retain run_trial.ps1 before running the capture lifecycle series.'
}
$endpointLines = & dotnet $player --list
if ($LASTEXITCODE -ne 0) { throw 'Unable to enumerate active Windows audio endpoints.' }
$endpoints = @($endpointLines | ForEach-Object { $_ | ConvertFrom-Json })
$sourceEndpoint = @($endpoints | Where-Object {
    $_.id -eq $SourceDeviceId -and $_.flow -eq 'Render' -and $_.sampleRate -eq 48000 -and $_.channels -eq 2
})
$sinkEndpoint = @($endpoints | Where-Object {
    $_.id -eq $SinkDeviceId -and $_.flow -eq 'Capture' -and $_.sampleRate -eq 48000 -and $_.channels -eq 2
})
if ($sourceEndpoint.Count -ne 1 -or $sinkEndpoint.Count -ne 1) {
    throw 'The explicitly selected Source and Sink endpoints must be present 48 kHz stereo endpoints.'
}
New-Item -ItemType Directory -Path $EvidenceRoot | Out-Null
$EvidenceRoot = [IO.Path]::GetFullPath($EvidenceRoot)

$playbackSeconds = ($Cycles * ($Seconds + 14)) + 30
$sourceWav = Join-Path $EvidenceRoot 'persistent-source-tone.wav'
$sourceGenerationPath = Join-Path $EvidenceRoot 'source-generation.json'
$sourceGenerationLines = & dotnet $player --generate-tone --wav $sourceWav --seconds "$playbackSeconds" `
    --frequency "$ToneFrequency" --amplitude '0.1'
if ($LASTEXITCODE -ne 0) { throw 'Could not generate the long source tone for the capture lifecycle experiment.' }
$sourceGenerationLines | Set-Content -LiteralPath $sourceGenerationPath
$sourceGeneration = Get-Content -LiteralPath $sourceGenerationPath -Raw | ConvertFrom-Json
$sourceWavSha256 = (Get-FileHash -LiteralPath $sourceWav -Algorithm SHA256).Hash.ToLowerInvariant()
$sourceWavInfo = Get-Item -LiteralPath $sourceWav

$readyFile = Join-Path $EvidenceRoot 'persistent-source-playing.json'
$sourcePlayerStdout = Join-Path $EvidenceRoot 'persistent-source-player.stdout.json'
$sourcePlayerStderr = Join-Path $EvidenceRoot 'persistent-source-player.stderr.txt'
$quotedArguments = @(
    $player, '--play', '--device-id', $SourceDeviceId, '--expect-name', $sourceEndpoint[0].name,
    '--wav', $sourceWav, '--ready-file', $readyFile, '--buffer-ms', "$BufferMs"
) | ForEach-Object { '"' + $_.Replace('"', '\"') + '"' }
$sourcePlayer = $null
$trials = [System.Collections.Generic.List[object]]::new()
$seriesStartedUtc = (Get-Date).ToUniversalTime().ToString('o')
$summaryPath = Join-Path $EvidenceRoot 'series-summary.json'

try {
    $sourcePlayer = Start-Process -FilePath 'dotnet' -ArgumentList ($quotedArguments -join ' ') -PassThru -NoNewWindow `
        -RedirectStandardOutput $sourcePlayerStdout -RedirectStandardError $sourcePlayerStderr
    $readyDeadline = (Get-Date).AddSeconds(20)
    while (!(Test-Path -LiteralPath $readyFile) -and (Get-Date) -lt $readyDeadline -and !$sourcePlayer.HasExited) {
        Start-Sleep -Milliseconds 100
    }
    if (!(Test-Path -LiteralPath $readyFile)) {
        throw 'The persistent source player did not reach its ready state.'
    }
    $sourcePlaying = Get-Content -LiteralPath $readyFile -Raw | ConvertFrom-Json

    $shell = (Get-Process -Id $PID).Path
    for ($index = 0; $index -lt $Cycles; $index++) {
        $cycleName = 'capture-{0:D2}' -f ($index + 1)
        $cycleDirectory = Join-Path $EvidenceRoot $cycleName
        New-Item -ItemType Directory -Path $cycleDirectory | Out-Null
        $childStdout = Join-Path $cycleDirectory 'runner.stdout.txt'
        $childStderr = Join-Path $cycleDirectory 'runner.stderr.txt'
        $childArgs = @(
            '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', ('"{0}"' -f $runner),
            '-SourceDeviceId', ('"{0}"' -f $SourceDeviceId),
            '-SinkDeviceId', ('"{0}"' -f $SinkDeviceId),
            '-Seconds', "$Seconds", '-BufferMs', "$BufferMs",
            '-Amplitude', '0.1', '-ToneFrequency', "$ToneFrequency", '-ToneAnalysisSkipSeconds', '0',
            '-AllowInitialSilenceFrames', '480', '-ExternalPlaybackProcessId', "$($sourcePlayer.Id)",
            '-RequireWifiDiagnostics', '-CaptureAudioDiagnostics',
            '-ExpectedTargetFrames', "$ExpectedTargetFrames",
            '-EvidenceDirectory', ('"{0}"' -f $cycleDirectory)
        )
        if ($CaptureUsbTransportDiagnostics) { $childArgs += '-CaptureUsbTransportDiagnostics' }
        if ($CaptureUnderflowTrace) { $childArgs += '-CaptureUnderflowTrace' }
        $childProcess = Start-Process -FilePath $shell -ArgumentList ($childArgs -join ' ') -PassThru -Wait -WindowStyle Hidden `
            -RedirectStandardOutput $childStdout -RedirectStandardError $childStderr

        $receiptPath = Join-Path $cycleDirectory 'trial-receipt.json'
        $receipt = $null
        if (Test-Path -LiteralPath $receiptPath) {
            try { $receipt = Get-Content -LiteralPath $receiptPath -Raw | ConvertFrom-Json } catch { }
        }
        $after20Outcome = $null
        $after100Outcome = $null
        if ($null -ne $receipt -and (Test-Path -LiteralPath (Join-Path $cycleDirectory 'sink-capture.wav'))) {
            $wav = Join-Path $cycleDirectory 'sink-capture.wav'
            $after20Path = Join-Path $cycleDirectory 'tone-after-20ms-analysis.json'
            $after100Path = Join-Path $cycleDirectory 'tone-after-100ms-analysis.json'
            & dotnet $player --analyze-tone --wav $wav --frequency "$ToneFrequency" --window-ms 20 --skip-seconds '0.02' |
                Set-Content -LiteralPath $after20Path
            $after20Exit = $LASTEXITCODE
            & dotnet $player --analyze-tone --wav $wav --frequency "$ToneFrequency" --window-ms 20 --skip-seconds '0.1' |
                Set-Content -LiteralPath $after100Path
            $after100Exit = $LASTEXITCODE
            try { $after20Outcome = (Get-Content -LiteralPath $after20Path -Raw | ConvertFrom-Json).outcome } catch { }
            try { $after100Outcome = (Get-Content -LiteralPath $after100Path -Raw | ConvertFrom-Json).outcome } catch { }
        } else {
            $after20Exit = $null
            $after100Exit = $null
        }
        $trials.Add([ordered]@{
            cycle = $index + 1
            processExitCode = $childProcess.ExitCode
            outcome = if ($null -ne $receipt) { $receipt.outcome } else { 'NOT-RUN' }
            toneRawOutcome = if ($null -ne $receipt) { $receipt.toneAnalysis.outcome } else { $null }
            toneStartupDisposition = if ($null -ne $receipt) { $receipt.toneStartupDisposition.disposition } else { $null }
            toneQualificationOutcome = if ($null -ne $receipt) { $receipt.toneQualificationOutcome } else { $null }
            toneAfter20msOutcome = $after20Outcome
            toneAfter20msExitCode = $after20Exit
            toneAfter100msOutcome = $after100Outcome
            toneAfter100msExitCode = $after100Exit
            initial10msMaximumAbsoluteSample = if ($null -ne $receipt) { $receipt.toneAnalysis.firstCapturedWindowMaximumAbsoluteSample } else { $null }
            second10msMaximumAbsoluteSample = if ($null -ne $receipt) { $receipt.toneAnalysis.secondCapturedWindowMaximumAbsoluteSample } else { $null }
            third10msRequestedToneRms = if ($null -ne $receipt) { $receipt.toneAnalysis.thirdCapturedWindowRequestedToneRms } else { $null }
            capturedFrames = if ($null -ne $receipt) { $receipt.hostCapturedFrames } else { $null }
            hostPositionGaps = if ($null -ne $receipt) { $receipt.hostDevicePositionGapFrames } else { $null }
            hostPositionOverlaps = if ($null -ne $receipt) { $receipt.hostDevicePositionOverlapFrames } else { $null }
            hostErrors = if ($null -ne $receipt) { @($receipt.hostContinuityFailures) } else { @() }
            sourceSessionResets = if ($null -ne $receipt) { $receipt.sourceHidCaptureWindow.counterDeltas.txSessionResets } else { $null }
            sourceTxErrors = if ($null -ne $receipt) { $receipt.sourceHidCaptureWindow.counterDeltas.txSendErrors } else { $null }
            sinkRxMissingPackets = if ($null -ne $receipt) { $receipt.sinkHidCaptureWindow.counterDeltas.rxMissingPackets } else { $null }
            sinkRxDrops = if ($null -ne $receipt) { $receipt.sinkHidCaptureWindow.counterDeltas.rxRingDropped } else { $null }
            sinkUsbUnderflowFrames = if ($null -ne $receipt) { $receipt.sinkHidCaptureWindow.counterDeltas.rxUsbUnderflow } else { $null }
            sinkSteadyUsbUnderflowFrames = if ($null -ne $receipt) { $receipt.steadyStateAnalysis.sinkWindow.counterDeltas.rxUsbUnderflow } else { $null }
            sinkHardUnderflowFrames = if ($null -ne $receipt) { $receipt.audioStartupDiagnosticsWindow.hardUnderflowFrames } else { $null }
            sinkSessionResetSilenceFrames = if ($null -ne $receipt) { $receipt.audioStartupDiagnosticsWindow.sessionResetSilenceFrames } else { $null }
            sinkFirstReadAvailableFrames = if ($null -ne $receipt) { $receipt.audioStartupDiagnosticsWindow.streamStartTelemetry.firstReadAvailableFrames } else { $null }
            sinkInputReports = if ($null -ne $receipt) { $receipt.sinkHidCaptureWindow.statusReportsInBoundedInterval } else { $null }
            sinkInputTimeouts = if ($null -ne $receipt) { $receipt.sinkHidCaptureWindow.inputTimeouts } else { $null }
            usbTransportDiagnosticsOutcome = if ($null -ne $receipt) { $receipt.usbTransportDiagnosticsOutcome } else { $null }
            usbTransportCounterDeltas = if ($null -ne $receipt) { $receipt.usbTransportDiagnosticsCounterDeltas } else { $null }
            underflowTraceOutcome = if ($null -ne $receipt) { $receipt.underflowTraceOutcome } else { $null }
            underflowTraceLatestTotalEvents = if ($null -ne $receipt -and $null -ne $receipt.underflowTraceLastSample) { $receipt.underflowTraceLastSample.totalEventsLow16 } else { $null }
            underflowTraceLatestOverwriteCount = if ($null -ne $receipt -and $null -ne $receipt.underflowTraceLastSample) { $receipt.underflowTraceLastSample.overwrittenEventsLow16 } else { $null }
            sinkStartupDisposition = if ($null -ne $receipt) { $receipt.firmwareStartupEvents.sinkUsbUnderflow.disposition } else { $null }
            persistentSourceRunningAfterCycle = if ($null -ne $receipt) { $receipt.externalPlaybackStillRunningAfterCapture } else { $false }
            evidenceDirectory = $cycleName
        })
        $latestTrial = $trials[$trials.Count - 1]
        Write-Output "Capture cycle $($index + 1)/$Cycles : outcome=$($latestTrial.outcome), startup=$($latestTrial.toneStartupDisposition), after100ms=$($latestTrial.toneAfter100msOutcome)."
        if ($sourcePlayer.HasExited) {
            Write-Output 'Persistent source player exited; the remaining cycles are NOT-RUN.'
            break
        }
    }
} finally {
    if ($null -ne $sourcePlayer -and !$sourcePlayer.HasExited) {
        Stop-Process -Id $sourcePlayer.Id -ErrorAction SilentlyContinue
        $sourcePlayer.WaitForExit(5000) | Out-Null
    }
}

$passCount = @($trials | Where-Object { $_.outcome -eq 'PASS' }).Count
$failCount = @($trials | Where-Object { $_.outcome -eq 'FAIL' }).Count
$inconclusiveCount = @($trials | Where-Object { $_.outcome -eq 'INCONCLUSIVE' }).Count
$notRunCount = $Cycles - $trials.Count
$summary = [ordered]@{
    schema = 'widac-persistent-source-capture-lifecycle-v1'
    evidenceClass = 'PHYSICAL-HOST-AND-FIRMWARE'
    outcome = if ($trials.Count -ne $Cycles) { 'INCOMPLETE' } elseif ($failCount -gt 0) { 'FAIL' } elseif ($inconclusiveCount -gt 0) { 'INCONCLUSIVE' } else { 'PASS' }
    cyclesRequested = $Cycles
    cyclesCompleted = $trials.Count
    cyclesPass = $passCount
    cyclesFail = $failCount
    cyclesInconclusive = $inconclusiveCount
    cyclesNotRun = $notRunCount
    captureSeconds = $Seconds
    captureBufferMs = $BufferMs
    captureMode = 'WASAPI exclusive PCM16 stereo 48 kHz'
    usbTransportDiagnosticsRequested = [bool]$CaptureUsbTransportDiagnostics
    underflowTraceRequested = [bool]$CaptureUnderflowTrace
    persistentPlaybackFrequencyHz = $ToneFrequency
    persistentPlaybackAmplitudePeak = 0.1
    persistentPlaybackDurationSeconds = $playbackSeconds
    persistentPlaybackWavSha256 = $sourceWavSha256
    persistentPlaybackWavBytes = $sourceWavInfo.Length
    persistentPlaybackSourcePcmSha256 = $sourceGeneration.sourcePcmSha256
    persistentPlaybackProcessId = if ($null -ne $sourcePlayer) { $sourcePlayer.Id } else { $null }
    persistentPlaybackReady = $null -ne $sourcePlayer
    playbackOpenedOnce = $true
    noBoardReflashOrComPort = $true
    sourceFirmwareSha256 = $SourceFirmwareSha256.ToLowerInvariant()
    sinkFirmwareSha256 = $SinkFirmwareSha256.ToLowerInvariant()
    timestampBoundaryPolicy = 'A 20 ms provisional guard reconciles Report 3 and Report 6 windows; near-boundary startup events remain INCONCLUSIVE because absolute HID timestamp skew is uncalibrated.'
    interpretation = 'This experiment keeps the Source WASAPI render session open and toggles only Sink WASAPI capture, isolating capture activation from a new Source playback session. Each cycle retains raw PCM and raw startup analysis; 20 ms and 100 ms post-start analyses are separate diagnostic views.'
    trials = @($trials)
    startedUtc = $seriesStartedUtc
    completedUtc = (Get-Date).ToUniversalTime().ToString('o')
    deviceIdsOmitted = $true
}
$summary | ConvertTo-Json -Depth 9 | Set-Content -LiteralPath $summaryPath
Write-Output "Series summary: $summaryPath"
Write-Output "Series outcome: $($summary.outcome)"
if ($summary.outcome -ne 'PASS') { exit 4 }

param(
    [Parameter(Mandatory = $true)][string]$SourceDeviceId,
    [Parameter(Mandatory = $true)][string]$SinkDeviceId,
    [ValidateRange(10, 1800)][int]$Seconds = 30,
    [ValidateRange(3, 250)][int]$BufferMs = 40,
    [int]$PlaybackBufferMs = -1,
    [ValidateSet('exclusive', 'shared')][string]$CaptureMode = 'exclusive',
    [ValidateSet('auto', 'naudio', 'direct-client')][string]$CaptureImplementation = 'auto',
    [ValidateSet('default', 'category-only', 'raw')][string]$SharedProcessingMode = 'default',
    [ValidateSet('pcm16', 'mix')][string]$CaptureFormat = 'pcm16',
    [ValidateRange(0.001, 0.5)][double]$Amplitude = 0.1,
    [ValidateSet('tone', 'sequence')][string]$Signal = 'tone',
    [string]$EvidenceDirectory = (Join-Path 'C:\cyd-diviner\widac-evidence' (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
)

$ErrorActionPreference = 'Stop'
if ($PlaybackBufferMs -eq -1) { $PlaybackBufferMs = $BufferMs }
if ($PlaybackBufferMs -lt 3 -or $PlaybackBufferMs -gt 250) {
    throw 'PlaybackBufferMs must be between 3 and 250 ms.'
}
if ($CaptureMode -eq 'shared' -and $Signal -eq 'sequence') {
    throw 'The exact sequence oracle is only supported by the exclusive direct-client recorder.'
}
if ($CaptureMode -eq 'exclusive' -and $CaptureFormat -ne 'pcm16') {
    throw 'The direct exclusive recorder currently accepts pcm16 only.'
}
$resolvedCaptureImplementation = if ($CaptureImplementation -eq 'auto') { 'direct-client' } else { $CaptureImplementation }
if ($CaptureMode -eq 'exclusive' -and $SharedProcessingMode -ne 'default') {
    throw 'SharedProcessingMode is available only for shared capture.'
}
if ($SharedProcessingMode -eq 'raw' -and $resolvedCaptureImplementation -ne 'direct-client') {
    throw 'Raw shared processing requires CaptureImplementation direct-client.'
}
if ($SharedProcessingMode -eq 'category-only' -and $resolvedCaptureImplementation -ne 'direct-client') {
    throw 'Shared category-only properties require CaptureImplementation direct-client.'
}
$player = Join-Path $PSScriptRoot 'bin\Release\net8.0-windows\WiDACHost.dll'
$capture = Join-Path $PSScriptRoot '..\host-capture\bin\Release\net8.0-windows\UsbAudioCapture.dll'
if (!(Test-Path $player) -or !(Test-Path $capture)) { throw 'Build both Windows host utilities before running a physical trial.' }
New-Item -ItemType Directory -Force -Path $EvidenceDirectory | Out-Null
$EvidenceDirectory = [IO.Path]::GetFullPath($EvidenceDirectory)

$endpointLines = & dotnet $player --list
if ($LASTEXITCODE -ne 0) { throw 'Unable to enumerate active Windows audio endpoints.' }
$endpoints = @($endpointLines | ForEach-Object { $_ | ConvertFrom-Json })

function Get-UsbCompositeRoot([string]$InstanceId) {
    $current = $InstanceId
    for ($depth = 0; $depth -lt 8 -and ![string]::IsNullOrWhiteSpace($current); $depth++) {
        if ($current -match '^USB\\VID_303A&PID_82D0\\') { return $current.ToUpperInvariant() }
        try {
            $parent = Get-PnpDeviceProperty -InstanceId $current -KeyName 'DEVPKEY_Device_Parent' -ErrorAction Stop
            $current = [string]$parent.Data
        } catch { return $null }
    }
    return $null
}

function Get-AudioUsbRoot([string]$EndpointId) {
    $instanceId = "SWD\MMDEVAPI\$EndpointId"
    $matches = @(Get-PnpDevice -PresentOnly -Class AudioEndpoint | Where-Object { $_.InstanceId -ieq $instanceId })
    if ($matches.Count -ne 1) { return $null }
    return Get-UsbCompositeRoot -InstanceId $matches[0].InstanceId
}

function Get-WiDACHidRoleRoots {
    $roles = @{}
    foreach ($device in (Get-PnpDevice -PresentOnly -Class HIDClass)) {
        if ($device.InstanceId -notlike 'USB\VID_303A&PID_82D0&MI_03\*') { continue }
        try {
            $description = [string](Get-PnpDeviceProperty -InstanceId $device.InstanceId -KeyName 'DEVPKEY_Device_BusReportedDeviceDesc' -ErrorAction Stop).Data
        } catch { continue }
        $role = if ($description -eq 'WiDAC UDP Source status') { 'source' } elseif ($description -eq 'WiDAC UDP Sink status') { 'sink' } else { $null }
        if ($null -eq $role) { continue }
        $root = Get-UsbCompositeRoot -InstanceId $device.InstanceId
        if ($null -ne $root) { $roles[$root] = $role }
    }
    return $roles
}

# Windows can retain an old UAC interface label when firmware changes a string
# descriptor without changing VID/PID/bcdDevice. Resolve each explicitly chosen
# audio endpoint through PnP to its USB composite and match it to the role HID.
$source = @($endpoints | Where-Object { $_.id -eq $SourceDeviceId -and $_.flow -eq 'Render' -and $_.sampleRate -eq 48000 -and $_.channels -eq 2 })
$sink = @($endpoints | Where-Object { $_.id -eq $SinkDeviceId -and $_.flow -eq 'Capture' -and $_.sampleRate -eq 48000 -and $_.channels -eq 2 })
$mappingStarted = Get-Date
$mappingDeadline = $mappingStarted.AddSeconds(8)
do {
    $sourceUsbRoot = if ($source.Count -eq 1) { Get-AudioUsbRoot -EndpointId $source[0].id } else { $null }
    $sinkUsbRoot = if ($sink.Count -eq 1) { Get-AudioUsbRoot -EndpointId $sink[0].id } else { $null }
    $hidRoleRoots = Get-WiDACHidRoleRoots
    $sourceRoleVerified = $null -ne $sourceUsbRoot -and $hidRoleRoots[$sourceUsbRoot] -eq 'source'
    $sinkRoleVerified = $null -ne $sinkUsbRoot -and $hidRoleRoots[$sinkUsbRoot] -eq 'sink'
    $mappingReady = $source.Count -eq 1 -and $sink.Count -eq 1 -and $sourceRoleVerified -and
        $sinkRoleVerified -and $sourceUsbRoot -ne $sinkUsbRoot
    if (!$mappingReady -and (Get-Date) -lt $mappingDeadline) { Start-Sleep -Milliseconds 250 }
} while (!$mappingReady -and (Get-Date) -lt $mappingDeadline)
$mappingWaitMs = [math]::Round(((Get-Date) - $mappingStarted).TotalMilliseconds, 0)
if ($source.Count -ne 1 -or $sink.Count -ne 1 -or !$sourceRoleVerified -or !$sinkRoleVerified -or $sourceUsbRoot -eq $sinkUsbRoot) {
    [ordered]@{
        schema = 'widac-physical-trial-v1'; outcome = 'NOT-RUN';
        reason = 'The exact selected 48 kHz stereo endpoints could not be associated with separate Source and Sink HID role interfaces through Windows PnP.'
        endpoints = @($endpoints | Select-Object flow,name,sampleRate,channels)
        sourceRoleVerified = [bool]$sourceRoleVerified
        sinkRoleVerified = [bool]$sinkRoleVerified
        mappingWaitMs = $mappingWaitMs
        endpointIdsOmitted = $true
    } | ConvertTo-Json -Depth 5 | Write-Output
    exit 3
}

$toneSeconds = $Seconds + 10
$sourceWav = Join-Path $EvidenceDirectory "source-$Signal.wav"
$captureWav = Join-Path $EvidenceDirectory 'sink-capture.wav'
$readyFile = Join-Path $EvidenceDirectory 'source-playing.json'
$playerOut = Join-Path $EvidenceDirectory 'player.stdout.json'
$playerErr = Join-Path $EvidenceDirectory 'player.stderr.txt'
$captureOut = Join-Path $EvidenceDirectory 'capture.stdout.json'
$captureErr = Join-Path $EvidenceDirectory 'capture.stderr.txt'
$sourceHidPath = Join-Path $EvidenceDirectory 'source-hid.jsonl'
$sinkHidPath = Join-Path $EvidenceDirectory 'sink-hid.jsonl'
$sourceHidOut = Join-Path $EvidenceDirectory 'source-hid.stdout.json'
$sourceHidErr = Join-Path $EvidenceDirectory 'source-hid.stderr.txt'
$sinkHidOut = Join-Path $EvidenceDirectory 'sink-hid.stdout.json'
$sinkHidErr = Join-Path $EvidenceDirectory 'sink-hid.stderr.txt'

function Start-DotnetProcess([string[]]$arguments, [string]$stdoutPath, [string]$stderrPath, [switch]$Wait) {
    $quoted = @($arguments | ForEach-Object { '"' + $_.Replace('"', '\"') + '"' }) -join ' '
    $startParameters = @{
        FilePath = 'dotnet'
        ArgumentList = $quoted
        NoNewWindow = $true
        PassThru = $true
        RedirectStandardOutput = $stdoutPath
        RedirectStandardError = $stderrPath
    }
    if ($Wait) { $startParameters.Wait = $true }
    Start-Process @startParameters
}

if ($Signal -eq 'tone') {
    & dotnet $player --generate-tone --wav $sourceWav --seconds $toneSeconds --frequency 997 --amplitude "$Amplitude" | Set-Content (Join-Path $EvidenceDirectory 'source-generation.json')
} else {
    & dotnet $player --generate --wav $sourceWav --seconds $toneSeconds --first-sequence 0 | Set-Content (Join-Path $EvidenceDirectory 'source-generation.json')
}
if ($LASTEXITCODE -ne 0) { throw "The deterministic $Signal source could not be generated." }

$hidDuration = $toneSeconds + 4
$sourceHid = Start-DotnetProcess -arguments @($player,'--hid-capture','--product-contains','Source','--seconds',"$hidDuration",'--output',$sourceHidPath) -stdoutPath $sourceHidOut -stderrPath $sourceHidErr
$sinkHid = Start-DotnetProcess -arguments @($player,'--hid-capture','--product-contains','Sink','--seconds',"$hidDuration",'--output',$sinkHidPath) -stdoutPath $sinkHidOut -stderrPath $sinkHidErr
$play = Start-DotnetProcess -arguments @($player,'--play','--device-id',$SourceDeviceId,'--expect-name',$source[0].name,'--wav',$sourceWav,'--ready-file',$readyFile,'--buffer-ms',"$PlaybackBufferMs") -stdoutPath $playerOut -stderrPath $playerErr

$readyDeadline = (Get-Date).AddSeconds(20)
while (!(Test-Path $readyFile) -and (Get-Date) -lt $readyDeadline -and !$play.HasExited) { Start-Sleep -Milliseconds 100 }
if (!(Test-Path $readyFile)) {
    if (!$play.HasExited) { Stop-Process -Id $play.Id -Force }
    throw 'The source player did not reach its ready state.'
}
Start-Sleep -Seconds 2

$strictCapture = if ($Signal -eq 'sequence' -and $CaptureMode -eq 'exclusive') { 'true' } else { 'false' }
$sequenceOracle = if ($Signal -eq 'sequence' -and $CaptureMode -eq 'exclusive') { 'true' } else { 'false' }
if ($CaptureMode -eq 'exclusive') {
    $captureArgs = @($capture,'--device-id',$SinkDeviceId,'--mode','exclusive','--format','pcm16','--implementation','direct-client','--buffer-ms',"$BufferMs",'--seconds',"$Seconds",'--output',$captureWav,'--strict-continuity',$strictCapture,'--sequence-oracle',$sequenceOracle)
} else {
    if ($resolvedCaptureImplementation -eq 'direct-client') {
        $captureArgs = @($capture,'--device-id',$SinkDeviceId,'--mode','shared','--format',$CaptureFormat,'--implementation','direct-client','--buffer-ms',"$BufferMs",'--seconds',"$Seconds",'--output',$captureWav,'--strict-continuity','false','--sequence-oracle','false','--raw-shared',"$($SharedProcessingMode -eq 'raw')",'--shared-category-only',"$($SharedProcessingMode -eq 'category-only')")
    } else {
        if ($SharedProcessingMode -ne 'default') { throw 'Shared client properties require the direct-client recorder.' }
        $captureArgs = @($capture,'--device-id',$SinkDeviceId,'--mode','shared','--format',$CaptureFormat,'--implementation','naudio','--event-sync','false','--buffer-ms',"$BufferMs",'--seconds',"$Seconds",'--output',$captureWav)
    }
}
$captureProcess = Start-DotnetProcess -arguments $captureArgs -stdoutPath $captureOut -stderrPath $captureErr -Wait
$captureProcess.Refresh()
$captureProcessExited = $captureProcess.HasExited
$captureExitCode = $null
if ($captureProcessExited) { $captureExitCode = $captureProcess.ExitCode }
$captureReport = $null
if (Test-Path $captureOut) { try { $captureReport = Get-Content $captureOut -Raw | ConvertFrom-Json } catch {} }
$hostContinuityFailures = @()
if ($resolvedCaptureImplementation -eq 'direct-client' -and $null -eq $captureReport) {
    $hostContinuityFailures += 'capture_receipt_missing_or_invalid'
} elseif ($resolvedCaptureImplementation -eq 'direct-client') {
    if ($captureReport.recordingDisposition -ne 'PASS') { $hostContinuityFailures += 'recording_not_complete' }
    if (!$captureReport.enoughFrames) { $hostContinuityFailures += 'insufficient_captured_frames' }
    if ($captureReport.silentPacketCount -ne 0) { $hostContinuityFailures += 'wasapi_silent_packet' }
    if ($captureReport.discontinuityPacketCount -ne 0) { $hostContinuityFailures += 'wasapi_data_discontinuity' }
    if ($captureReport.timestampErrorPacketCount -ne 0) { $hostContinuityFailures += 'wasapi_timestamp_error' }
    if ($captureReport.devicePositionDiscontinuityCount -ne 0 -or
        $captureReport.devicePositionGapFrames -ne 0 -or $captureReport.devicePositionOverlapFrames -ne 0) {
        $hostContinuityFailures += 'device_position_discontinuity'
    }
    if ($captureReport.bufferErrorCount -ne 0) { $hostContinuityFailures += 'wasapi_buffer_error' }
    if ($captureReport.eventTimeoutCount -ne 0) { $hostContinuityFailures += 'event_wait_timeout' }
    if ($captureReport.hostServiceDeadlineMissCount -ne 0) { $hostContinuityFailures += 'host_service_deadline_miss' }
}
$hostContinuityClean = if ($resolvedCaptureImplementation -eq 'direct-client') { $null -ne $captureReport -and $hostContinuityFailures.Count -eq 0 } else { $null }

$toneReport = $null
$toneExit = $null
if ($Signal -eq 'tone' -and (Test-Path $captureWav)) {
    if ($CaptureMode -eq 'shared') {
        $toneAnalyzer = Join-Path $PSScriptRoot '..\tools\analyze_shared_tone.py'
        & python $toneAnalyzer --wav $captureWav --frequency 997 --skip-seconds 0.1 | Set-Content (Join-Path $EvidenceDirectory 'tone-analysis.json')
    } else {
        & dotnet $player --analyze-tone --wav $captureWav --frequency 997 --window-ms 20 --skip-seconds 0.1 | Set-Content (Join-Path $EvidenceDirectory 'tone-analysis.json')
    }
    $toneExit = $LASTEXITCODE
    if (Test-Path (Join-Path $EvidenceDirectory 'tone-analysis.json')) {
        $toneReport = Get-Content (Join-Path $EvidenceDirectory 'tone-analysis.json') -Raw | ConvertFrom-Json
    }
}

$play.WaitForExit(15000) | Out-Null
if (!$play.HasExited) { Stop-Process -Id $play.Id -Force }
$sourceHid.WaitForExit(15000) | Out-Null
$sinkHid.WaitForExit(15000) | Out-Null
if (!$sourceHid.HasExited) { Stop-Process -Id $sourceHid.Id -Force }
if (!$sinkHid.HasExited) { Stop-Process -Id $sinkHid.Id -Force }

$sourceStatus = $null
$sinkStatus = $null
if (Test-Path $sourceHidOut) { try { $sourceStatus = Get-Content $sourceHidOut -Raw | ConvertFrom-Json } catch {} }
if (Test-Path $sinkHidOut) { try { $sinkStatus = Get-Content $sinkHidOut -Raw | ConvertFrom-Json } catch {} }
$sourceCounters = $sourceStatus.counterDeltas
$sinkCounters = $sinkStatus.counterDeltas
$sourceWindow = $null
$sinkWindow = $null
$sourceSteadyStateWindow = $null
$sinkSteadyStateWindow = $null
$steadyStateWarmupMs = 250
if ($null -ne $captureReport -and $captureReport.streamStartedUtc -and $captureReport.streamStoppedUtc) {
    $startUtc = ([DateTimeOffset]$captureReport.streamStartedUtc).ToUniversalTime().ToString('o')
    $endUtc = ([DateTimeOffset]$captureReport.streamStoppedUtc).ToUniversalTime().ToString('o')
    $sourceWindowLines = & dotnet $player --hid-window --log $sourceHidPath --start-utc $startUtc --end-utc $endUtc
    if ($LASTEXITCODE -in @(0,4)) { try { $sourceWindow = ($sourceWindowLines -join "`n") | ConvertFrom-Json } catch {} }
    $sinkWindowLines = & dotnet $player --hid-window --log $sinkHidPath --start-utc $startUtc --end-utc $endUtc
    if ($LASTEXITCODE -in @(0,4)) { try { $sinkWindow = ($sinkWindowLines -join "`n") | ConvertFrom-Json } catch {} }
    $steadyStartUtc = ([DateTimeOffset]$captureReport.streamStartedUtc).AddMilliseconds($steadyStateWarmupMs).ToUniversalTime().ToString('o')
    $sourceSteadyLines = & dotnet $player --hid-window --log $sourceHidPath --start-utc $steadyStartUtc --end-utc $endUtc
    if ($LASTEXITCODE -in @(0,4)) { try { $sourceSteadyStateWindow = ($sourceSteadyLines -join "`n") | ConvertFrom-Json } catch {} }
    $sinkSteadyLines = & dotnet $player --hid-window --log $sinkHidPath --start-utc $steadyStartUtc --end-utc $endUtc
    if ($LASTEXITCODE -in @(0,4)) { try { $sinkSteadyStateWindow = ($sinkSteadyLines -join "`n") | ConvertFrom-Json } catch {} }
}
$sourceWindowCounters = $sourceWindow.counterDeltas
$sinkWindowCounters = $sinkWindow.counterDeltas
$sourceClean = $null -ne $sourceWindowCounters -and $sourceWindow.outcome -eq 'PASS' -and
    $sourceStatus.outcome -eq 'PASS' -and $sourceStatus.role -eq 'source' -and
    $sourceStatus.reportVersion -eq 2 -and $sourceCounters.txPeerAssociated -and $sourceWindowCounters.txDatagrams -gt 0 -and
    $sourceWindowCounters.txRingDropped -eq 0 -and $sourceWindowCounters.txSourceUnderflow -eq 0 -and
    $sourceWindowCounters.txSendErrors -eq 0 -and $sourceWindowCounters.txSendWouldBlock -eq 0 -and
    $sourceWindowCounters.txSendNoBuffer -eq 0 -and $sourceWindowCounters.txSendOtherErrors -eq 0 -and
    $sourceWindowCounters.txPeerJoinEvents -eq 0 -and $sourceWindowCounters.txPeerLeaveEvents -eq 0
$sinkClean = $null -ne $sinkWindowCounters -and $sinkWindow.outcome -eq 'PASS' -and
    $sinkStatus.outcome -eq 'PASS' -and $sinkStatus.role -eq 'sink' -and $sinkStatus.reportVersion -eq 2 -and
    $sinkWindowCounters.rxDatagrams -gt 0 -and $sinkWindowCounters.rxAccepted -gt 0 -and
    $sinkWindowCounters.rxBadDatagrams -eq 0 -and $sinkWindowCounters.rxMissingPackets -eq 0 -and
    $sinkWindowCounters.rxUsbUnderflow -eq 0 -and $sinkWindowCounters.rxRingDropped -eq 0 -and
    $sinkWindowCounters.rxFuturePackets -eq 0 -and $sinkWindowCounters.rxStalePackets -eq 0 -and
    $sinkWindowCounters.rxDuplicatePackets -eq 0 -and $sinkWindowCounters.rxFrameDiscontinuities -eq 0 -and
    $sinkWindowCounters.rxSequenceResyncs -eq 0 -and $sinkWindowCounters.rxSessionResets -eq 0
$signalPass = if ($Signal -eq 'tone') { $toneExit -eq 0 } else {
    $captureReport.strictOutcome -eq 'PASS' -and $captureReport.sequenceOracle.outcome -eq 'PASS'
}
$sourceSteadyCounters = $sourceSteadyStateWindow.counterDeltas
$sinkSteadyCounters = $sinkSteadyStateWindow.counterDeltas
$sourceSteadyClean = $null -ne $sourceSteadyCounters -and $sourceSteadyStateWindow.outcome -eq 'PASS' -and
    $sourceStatus.outcome -eq 'PASS' -and $sourceStatus.role -eq 'source' -and
    $sourceSteadyCounters.txDatagrams -gt 0 -and $sourceSteadyCounters.txRingDropped -eq 0 -and
    $sourceSteadyCounters.txSourceUnderflow -eq 0 -and $sourceSteadyCounters.txSendErrors -eq 0 -and
    $sourceSteadyCounters.txSendWouldBlock -eq 0 -and $sourceSteadyCounters.txSendNoBuffer -eq 0 -and
    $sourceSteadyCounters.txSendOtherErrors -eq 0 -and $sourceSteadyCounters.txPeerJoinEvents -eq 0 -and
    $sourceSteadyCounters.txPeerLeaveEvents -eq 0
$sinkSteadyClean = $null -ne $sinkSteadyCounters -and $sinkSteadyStateWindow.outcome -eq 'PASS' -and
    $sinkStatus.outcome -eq 'PASS' -and $sinkStatus.role -eq 'sink' -and
    $sinkSteadyCounters.rxDatagrams -gt 0 -and $sinkSteadyCounters.rxAccepted -gt 0 -and
    $sinkSteadyCounters.rxBadDatagrams -eq 0 -and $sinkSteadyCounters.rxMissingPackets -eq 0 -and
    $sinkSteadyCounters.rxUsbUnderflow -eq 0 -and $sinkSteadyCounters.rxRingDropped -eq 0 -and
    $sinkSteadyCounters.rxFuturePackets -eq 0 -and $sinkSteadyCounters.rxStalePackets -eq 0 -and
    $sinkSteadyCounters.rxDuplicatePackets -eq 0 -and $sinkSteadyCounters.rxFrameDiscontinuities -eq 0 -and
    $sinkSteadyCounters.rxSequenceResyncs -eq 0 -and $sinkSteadyCounters.rxSessionResets -eq 0
$steadyStateOutcome = if ($sourceSteadyClean -and $sinkSteadyClean -and $hostContinuityClean -and $signalPass) {
    'PASS'
} elseif ($CaptureMode -eq 'shared' -and $resolvedCaptureImplementation -eq 'naudio' -and $sourceSteadyClean -and $sinkSteadyClean -and $signalPass) {
    'INCONCLUSIVE'
} elseif ($CaptureMode -eq 'shared' -and $resolvedCaptureImplementation -eq 'direct-client') {
    'FAIL'
} elseif ($null -eq $sourceSteadyStateWindow -or $null -eq $sinkSteadyStateWindow) {
    'INCONCLUSIVE'
} else {
    'FAIL'
}
$outcome = if ($null -eq $captureExitCode) {
    'INCONCLUSIVE'
} elseif ($captureExitCode -ne 0 -or !$signalPass -or !$sourceClean -or !$sinkClean) {
    'FAIL'
} elseif ($resolvedCaptureImplementation -eq 'direct-client' -and $hostContinuityClean) {
    'PASS'
} elseif ($CaptureMode -eq 'shared' -and $resolvedCaptureImplementation -eq 'direct-client') {
    'FAIL'
} elseif ($CaptureMode -eq 'shared' -and $resolvedCaptureImplementation -eq 'naudio') {
    'INCONCLUSIVE'
} else {
    'FAIL'
}

$receipt = [ordered]@{
    schema = 'widac-physical-trial-v1'
    outcome = $outcome
    evidenceClass = 'PHYSICAL-HOST-AND-FIRMWARE'
    durationSeconds = $Seconds
    pnpRoleMappingWaitMs = $mappingWaitMs
    mode = "WASAPI $CaptureMode $CaptureFormat stereo 48 kHz"
    captureFormat = $CaptureFormat
    sharedProcessingMode = if ($CaptureMode -eq 'shared') { $SharedProcessingMode.ToUpperInvariant() } else { 'NOT-APPLICABLE' }
    bufferRequestMs = if ($CaptureMode -eq 'exclusive' -or $resolvedCaptureImplementation -eq 'naudio') { $BufferMs } else { $null }
    hostEventWaitTimeoutHintMs = if ($CaptureMode -eq 'shared' -and $resolvedCaptureImplementation -eq 'direct-client') { [math]::Max(3, [math]::Min(500, $BufferMs * 3)) } else { $null }
    playbackBufferRequestMs = $PlaybackBufferMs
    sourceEndpointName = $source[0].name
    sinkEndpointName = $sink[0].name
    endpointIdsOmitted = $true
    sourceRoleVerifiedThroughPnpHid = [bool]$sourceRoleVerified
    sinkRoleVerifiedThroughPnpHid = [bool]$sinkRoleVerified
    usbRootIdsOmitted = $true
    signal = $Signal
    sourceSignal = if ($Signal -eq 'tone') { "997 Hz, $([math]::Round($Amplitude * 100, 1))% peak, diagnostic signal; not for speaker monitoring" } else { 'Full-range PR28-compatible 24-bit frame index plus CRC-8 diagnostic; DO-NOT-MONITOR audibly' }
    sourceAmplitudePeak = if ($Signal -eq 'tone') { $Amplitude } else { $null }
    sourcePlaybackDurationSeconds = $toneSeconds
    captureExitCode = $captureExitCode
    captureProcessExited = [bool]$captureProcessExited
    captureRecordingDisposition = $captureReport.recordingDisposition
    captureStrictOutcome = $captureReport.strictOutcome
    captureStrictOutcomeReasons = $captureReport.strictOutcomeReasons
    hostContinuityClean = $hostContinuityClean
    hostContinuityFailures = $hostContinuityFailures
    captureImplementation = $resolvedCaptureImplementation
    hostContinuityMeasurement = if ($resolvedCaptureImplementation -eq 'direct-client') { 'Direct WASAPI device-position and buffer accounting' } else { 'NOT-MEASURED: NAudio shared event path exposes no device-position continuity counter' }
    toneExitCode = $toneExit
    toneAnalysis = $toneReport
    sourceHid = $sourceStatus
    sinkHid = $sinkStatus
    sourceHidCaptureWindow = $sourceWindow
    sinkHidCaptureWindow = $sinkWindow
    steadyStateAnalysis = [ordered]@{
        outcome = $steadyStateOutcome
        warmupMilliseconds = $steadyStateWarmupMs
        interpretation = 'Separate post-startup diagnostic window. The full-window outcome above remains authoritative and is not replaced by this result.'
        sourceCountersClean = [bool]$sourceSteadyClean
        sinkCountersClean = [bool]$sinkSteadyClean
        sourceWindow = $sourceSteadyStateWindow
        sinkWindow = $sinkSteadyStateWindow
    }
    sourceCountersClean = [bool]$sourceClean
    sinkCountersClean = [bool]$sinkClean
    captureOutput = [IO.Path]::GetFileName($captureWav)
}
$receiptPath = Join-Path $EvidenceDirectory 'trial-receipt.json'
$receipt | ConvertTo-Json -Depth 8 | Set-Content $receiptPath
Get-Content $captureOut -ErrorAction SilentlyContinue
Get-Content $playerOut -ErrorAction SilentlyContinue
Get-Content $sourceHidOut -ErrorAction SilentlyContinue
Get-Content $sinkHidOut -ErrorAction SilentlyContinue
Write-Output "Receipt: $receiptPath"
Write-Output "Trial outcome: $outcome"
if ($outcome -ne 'PASS') { exit 4 }

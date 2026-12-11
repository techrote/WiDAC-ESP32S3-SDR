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
    [ValidateRange(100, 6000)][double]$ToneFrequency = 997,
    [ValidateRange(0, 60)][double]$ToneAnalysisSkipSeconds = 0.1,
    [ValidateSet(0, 480)][int]$AllowInitialSilenceFrames = 0,
    [ValidateSet('tone', 'sequence')][string]$Signal = 'tone',
    [ValidateRange(0, 2147483647)][int]$ExternalPlaybackProcessId = 0,
    [switch]$RequireWifiDiagnostics,
    [switch]$CaptureAudioDiagnostics,
    [switch]$CaptureUsbTransportDiagnostics,
    [switch]$CaptureUnderflowTrace,
    [ValidateSet(960, 1200, 1440)][int]$ExpectedTargetFrames = 960,
    [string]$EvidenceDirectory = (Join-Path 'C:\cyd-diviner\widac-evidence' (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'TrialStartupPolicy.ps1')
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
if ($CaptureAudioDiagnostics -and !$RequireWifiDiagnostics) {
    throw 'CaptureAudioDiagnostics requires RequireWifiDiagnostics so the selected receiver HID is verified before probing.'
}
if ($CaptureUsbTransportDiagnostics -and !$RequireWifiDiagnostics) {
    throw 'CaptureUsbTransportDiagnostics requires RequireWifiDiagnostics so the selected receiver HID is verified before probing.'
}
if ($CaptureUnderflowTrace -and !$RequireWifiDiagnostics) {
    throw 'CaptureUnderflowTrace requires RequireWifiDiagnostics so the selected receiver HID is verified before probing.'
}
if ($AllowInitialSilenceFrames -gt 0 -and ($Signal -ne 'tone' -or $ToneAnalysisSkipSeconds -ne 0)) {
    throw 'A bounded startup-silence classification requires a tone signal and zero primary analysis skip.'
}
if ($AllowInitialSilenceFrames -gt 0 -and (!$RequireWifiDiagnostics -or !$CaptureAudioDiagnostics)) {
    throw 'A startup-silence classification requires PnP-verified HID and firmware audio diagnostics.'
}
if ($ExternalPlaybackProcessId -gt 0 -and ($Signal -ne 'tone' -or $CaptureMode -ne 'exclusive')) {
    throw 'Persistent external playback is supported only for exclusive tone capture trials.'
}
if ($ExternalPlaybackProcessId -gt 0 -and !$RequireWifiDiagnostics) {
    throw 'Persistent external playback trials require PnP-verified Source/Sink role diagnostics.'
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
$hidSharpAssembly = Join-Path $PSScriptRoot 'bin\Release\net8.0-windows\HidSharp.dll'
if (!(Test-Path $hidSharpAssembly)) { throw 'The host build must include HidSharp before PnP role verification can run.' }
Add-Type -Path $hidSharpAssembly -ErrorAction Stop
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

function Test-WifiFeatureReport4([object]$device, [string]$role) {
    $featureLength = $device.GetMaxFeatureReportLength()
    if ($featureLength -lt 57) { return $false }
    $stream = $null
    try {
        $stream = $device.Open()
        $report = New-Object byte[] $featureLength
        $report[0] = 4
        $stream.GetFeature($report)
        $expectedRoleCode = if ($role -eq 'source') { 1 } else { 2 }
        return $report[0] -eq 4 -and $report[1] -eq 1 -and $report[2] -eq $expectedRoleCode
    } catch {
        return $false
    } finally {
        if ($null -ne $stream) { $stream.Dispose() }
    }
}

function Get-WiDACHidRoleRoots {
    $roles = @{}
    $pnpDevices = @(Get-PnpDevice -PresentOnly -Class HIDClass)
    foreach ($device in [HidSharp.DeviceList]::Local.GetHidDevices(0x303A, 0x82D0)) {
        $productName = [string]$device.GetProductName()
        $role = if ($productName -eq 'WiDAC UDP Source status') { 'source' } elseif ($productName -eq 'WiDAC UDP Sink status') { 'sink' } else { $null }
        if ($null -eq $role) { continue }
        $devicePath = [string]$device.DevicePath
        if ($devicePath.Length -lt 4 -or !$devicePath.StartsWith('\\?\', [StringComparison]::OrdinalIgnoreCase)) { continue }
        $pathParts = $devicePath.Substring(4).Split('#')
        if ($pathParts.Length -lt 3 -or $pathParts[0] -ine 'HID') { continue }
        $instanceId = "HID\$($pathParts[1])\$($pathParts[2])"
        $pnpDevice = $pnpDevices | Where-Object { $_.InstanceId -ieq $instanceId } | Select-Object -First 1
        if ($null -eq $pnpDevice) { continue }
        $root = Get-UsbCompositeRoot -InstanceId $pnpDevice.InstanceId
        if ($null -ne $root) {
            $roles[$root] = [pscustomobject]@{
                role = $role
                featureReportLength = $device.GetMaxFeatureReportLength()
                wifiFeatureReport4Supported = Test-WifiFeatureReport4 $device $role
                pnpInstanceId = $pnpDevice.InstanceId
            }
        }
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
    $sourceRoleInfo = if ($null -ne $sourceUsbRoot) { $hidRoleRoots[$sourceUsbRoot] } else { $null }
    $sinkRoleInfo = if ($null -ne $sinkUsbRoot) { $hidRoleRoots[$sinkUsbRoot] } else { $null }
    $diagnosticSinkRoots = @($hidRoleRoots.Keys | Where-Object {
        $hidRoleRoots[$_].role -eq 'sink' -and $hidRoleRoots[$_].wifiFeatureReport4Supported
    })
    $diagnosticSourceRoots = @($hidRoleRoots.Keys | Where-Object {
        $hidRoleRoots[$_].role -eq 'source' -and $hidRoleRoots[$_].wifiFeatureReport4Supported
    })
    $sourceRoleVerified = $null -ne $sourceRoleInfo -and $sourceRoleInfo.role -eq 'source'
    $sourceWifiFeatureVerified = $diagnosticSourceRoots.Count -eq 1 -and
        $null -ne $sourceUsbRoot -and $sourceUsbRoot -eq $diagnosticSourceRoots[0]
    $sinkWifiFeatureVerified = $diagnosticSinkRoots.Count -eq 1 -and
        $null -ne $sinkUsbRoot -and $sinkUsbRoot -eq $diagnosticSinkRoots[0]
    $sinkRoleVerified = $null -ne $sinkRoleInfo -and $sinkRoleInfo.role -eq 'sink' -and
        (!$RequireWifiDiagnostics -or $sinkWifiFeatureVerified)
    $mappingReady = $source.Count -eq 1 -and $sink.Count -eq 1 -and $sourceRoleVerified -and
        $sinkRoleVerified -and (!$RequireWifiDiagnostics -or $sourceWifiFeatureVerified) -and
        $sourceUsbRoot -ne $sinkUsbRoot
    if (!$mappingReady -and (Get-Date) -lt $mappingDeadline) { Start-Sleep -Milliseconds 250 }
} while (!$mappingReady -and (Get-Date) -lt $mappingDeadline)
$mappingWaitMs = [math]::Round(((Get-Date) - $mappingStarted).TotalMilliseconds, 0)
if ($source.Count -ne 1 -or $sink.Count -ne 1 -or !$sourceRoleVerified -or !$sinkRoleVerified -or $sourceUsbRoot -eq $sinkUsbRoot) {
    [ordered]@{
        schema = 'widac-physical-trial-v1'; outcome = 'NOT-RUN';
        reason = if ($RequireWifiDiagnostics -and (!$sourceWifiFeatureVerified -or !$sinkWifiFeatureVerified)) {
            'The selected Source and Sink endpoints are not uniquely associated with devices that return a valid Wi-Fi diagnostics Feature report ID 4.'
        } else {
            'The exact selected 48 kHz stereo endpoints could not be associated with separate Source and Sink HID role interfaces through Windows PnP.'
        }
        endpoints = @($endpoints | Select-Object flow,name,sampleRate,channels)
        sourceRoleVerified = [bool]$sourceRoleVerified
        sinkRoleVerified = [bool]$sinkRoleVerified
        wifiDiagnosticsRequired = [bool]$RequireWifiDiagnostics
        sourceWifiDiagnosticsFeatureVerified = [bool]$sourceWifiFeatureVerified
        sinkWifiDiagnosticsFeatureVerified = [bool]$sinkWifiFeatureVerified
        sourceWifiDiagnosticsFeatureCandidateCount = $diagnosticSourceRoots.Count
        sinkWifiDiagnosticsFeatureCandidateCount = $diagnosticSinkRoots.Count
        mappingWaitMs = $mappingWaitMs
        endpointIdsOmitted = $true
    } | ConvertTo-Json -Depth 5 | Write-Output
    exit 3
}

$toneSeconds = if ($ExternalPlaybackProcessId -gt 0) { $Seconds } else { $Seconds + 10 }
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
$sinkFeaturePath = Join-Path $EvidenceDirectory 'sink-feature.jsonl'
$sinkFeatureOut = Join-Path $EvidenceDirectory 'sink-feature.stdout.json'
$sinkFeatureErr = Join-Path $EvidenceDirectory 'sink-feature.stderr.txt'
$sourceFeaturePath = Join-Path $EvidenceDirectory 'source-feature.jsonl'
$sourceFeatureOut = Join-Path $EvidenceDirectory 'source-feature.stdout.json'
$sourceFeatureErr = Join-Path $EvidenceDirectory 'source-feature.stderr.txt'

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

if ($ExternalPlaybackProcessId -gt 0) {
    if ($null -eq (Get-Process -Id $ExternalPlaybackProcessId -ErrorAction SilentlyContinue)) {
        throw "External source playback process $ExternalPlaybackProcessId is not running."
    }
    [ordered]@{
        schema = 'widac-external-playback-reference-v1'
        evidenceClass = 'HOST-CONTROL'
        processId = $ExternalPlaybackProcessId
        signal = $Signal
        frequencyHz = $ToneFrequency
        amplitudePeak = $Amplitude
        sourceSessionOwner = 'run_capture_lifecycle_series.ps1'
    } | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $EvidenceDirectory 'source-generation.json')
} else {
    if ($Signal -eq 'tone') {
        & dotnet $player --generate-tone --wav $sourceWav --seconds $toneSeconds --frequency "$ToneFrequency" --amplitude "$Amplitude" | Set-Content (Join-Path $EvidenceDirectory 'source-generation.json')
    } else {
        & dotnet $player --generate --wav $sourceWav --seconds $toneSeconds --first-sequence 0 | Set-Content (Join-Path $EvidenceDirectory 'source-generation.json')
    }
    if ($LASTEXITCODE -ne 0) { throw "The deterministic $Signal source could not be generated." }
}

$hidDuration = $toneSeconds + 4
$sourceHid = Start-DotnetProcess -arguments @($player,'--hid-capture','--product-contains','Source','--pnp-instance-id',$sourceRoleInfo.pnpInstanceId,'--seconds',"$hidDuration",'--output',$sourceHidPath) -stdoutPath $sourceHidOut -stderrPath $sourceHidErr
$sinkHid = Start-DotnetProcess -arguments @($player,'--hid-capture','--product-contains','Sink','--pnp-instance-id',$sinkRoleInfo.pnpInstanceId,'--seconds',"$hidDuration",'--output',$sinkHidPath) -stdoutPath $sinkHidOut -stderrPath $sinkHidErr
$sinkFeatureProbe = $null
$sourceFeatureProbe = $null
$audioStartupPreStartSample = $null
if ($RequireWifiDiagnostics) {
    $featurePseudonymSalt = [Convert]::ToHexString([System.Security.Cryptography.RandomNumberGenerator]::GetBytes(32))
    $sourceFeatureProbe = Start-DotnetProcess -arguments @($player,'--hid-feature-probe','--product-contains','Source','--pnp-instance-id',$sourceRoleInfo.pnpInstanceId,'--pseudonym-salt',$featurePseudonymSalt,'--seconds',"$hidDuration",'--interval-ms','500','--output',$sourceFeaturePath) -stdoutPath $sourceFeatureOut -stderrPath $sourceFeatureErr
    $sinkFeatureArguments = @($player,'--hid-feature-probe','--product-contains','Sink','--pnp-instance-id',$sinkRoleInfo.pnpInstanceId,'--pseudonym-salt',$featurePseudonymSalt,'--seconds',"$hidDuration",'--interval-ms','500','--output',$sinkFeaturePath)
    if ($CaptureAudioDiagnostics) { $sinkFeatureArguments += '--audio-diagnostics' }
    if ($CaptureUsbTransportDiagnostics) { $sinkFeatureArguments += '--usb-transport-diagnostics' }
    if ($CaptureUnderflowTrace) { $sinkFeatureArguments += '--underflow-trace' }
    $sinkFeatureProbe = Start-DotnetProcess -arguments $sinkFeatureArguments -stdoutPath $sinkFeatureOut -stderrPath $sinkFeatureErr
    if ($CaptureAudioDiagnostics) {
        # Report 6 is sampled every 500 ms; an already-running Source can reach WASAPI
        # Start before the first pre-start sample unless the feature stream is ready.
        # Missing telemetry remains INCONCLUSIVE and never suppresses the audio capture.
        $audioStartupPreStartSample = Wait-ForHidFeatureEvent -Path $sinkFeaturePath `
            -EventType 'audio_startup_diagnostics_state' -Process $sinkFeatureProbe -TimeoutMilliseconds 5000
    }
}
$play = $null
$externalPlaybackRunningAtCaptureStart = $null
if ($ExternalPlaybackProcessId -gt 0) {
    $externalPlaybackRunningAtCaptureStart = $null -ne (Get-Process -Id $ExternalPlaybackProcessId -ErrorAction SilentlyContinue)
    if (!$externalPlaybackRunningAtCaptureStart) { throw 'Persistent source playback stopped before sink capture began.' }
} else {
    $play = Start-DotnetProcess -arguments @($player,'--play','--device-id',$SourceDeviceId,'--expect-name',$source[0].name,'--wav',$sourceWav,'--ready-file',$readyFile,'--buffer-ms',"$PlaybackBufferMs") -stdoutPath $playerOut -stderrPath $playerErr
    $readyDeadline = (Get-Date).AddSeconds(20)
    while (!(Test-Path $readyFile) -and (Get-Date) -lt $readyDeadline -and !$play.HasExited) { Start-Sleep -Milliseconds 100 }
    if (!(Test-Path $readyFile)) {
        if (!$play.HasExited) { Stop-Process -Id $play.Id -Force }
        throw 'The source player did not reach its ready state.'
    }
    Start-Sleep -Seconds 2
}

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
$startupDiscontinuityAssessment = Get-WasapiStartupDiscontinuityDisposition $captureReport
$startupDiscontinuityDisposition = $startupDiscontinuityAssessment.disposition
$hostContinuityFailures = @()
if ($resolvedCaptureImplementation -eq 'direct-client' -and $null -eq $captureReport) {
    $hostContinuityFailures += 'capture_receipt_missing_or_invalid'
} elseif ($resolvedCaptureImplementation -eq 'direct-client') {
    if ($captureReport.recordingDisposition -ne 'PASS') { $hostContinuityFailures += 'recording_not_complete' }
    if (!$captureReport.enoughFrames) { $hostContinuityFailures += 'insufficient_captured_frames' }
    if ($captureReport.silentPacketCount -ne 0) { $hostContinuityFailures += 'wasapi_silent_packet' }
    if ($captureReport.discontinuityPacketCount -ne 0 -and
        $startupDiscontinuityDisposition -ne 'ACCEPTED-STARTUP-EVENT') {
        $hostContinuityFailures += 'wasapi_data_discontinuity'
    }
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
$toneSteadyReport = $null
$toneSteadyExit = $null
if ($Signal -eq 'tone' -and (Test-Path $captureWav)) {
    if ($CaptureMode -eq 'shared') {
        $toneAnalyzer = Join-Path $PSScriptRoot '..\tools\analyze_shared_tone.py'
        & python $toneAnalyzer --wav $captureWav --frequency "$ToneFrequency" --skip-seconds "$ToneAnalysisSkipSeconds" | Set-Content (Join-Path $EvidenceDirectory 'tone-analysis.json')
    } else {
        & dotnet $player --analyze-tone --wav $captureWav --frequency "$ToneFrequency" --window-ms 20 --skip-seconds "$ToneAnalysisSkipSeconds" | Set-Content (Join-Path $EvidenceDirectory 'tone-analysis.json')
    }
    $toneExit = $LASTEXITCODE
    if (Test-Path (Join-Path $EvidenceDirectory 'tone-analysis.json')) {
        $toneReport = Get-Content (Join-Path $EvidenceDirectory 'tone-analysis.json') -Raw | ConvertFrom-Json
    }
    if ($AllowInitialSilenceFrames -gt 0) {
        $steadySkipSeconds = $AllowInitialSilenceFrames / 48000.0
        $steadyAnalysisPath = Join-Path $EvidenceDirectory 'tone-steady-analysis.json'
        if ($CaptureMode -eq 'shared') {
            $steadyToneAnalyzer = Join-Path $PSScriptRoot '..\tools\analyze_shared_tone.py'
            & python $steadyToneAnalyzer --wav $captureWav --frequency "$ToneFrequency" --skip-seconds "$steadySkipSeconds" | Set-Content $steadyAnalysisPath
        } else {
            & dotnet $player --analyze-tone --wav $captureWav --frequency "$ToneFrequency" --window-ms 20 --skip-seconds "$steadySkipSeconds" | Set-Content $steadyAnalysisPath
        }
        $toneSteadyExit = $LASTEXITCODE
        if (Test-Path $steadyAnalysisPath) {
            try { $toneSteadyReport = Get-Content $steadyAnalysisPath -Raw | ConvertFrom-Json } catch {}
        }
    }
}
$toneStartupDisposition = if ($Signal -ne 'tone') {
    [ordered]@{ disposition = 'NOT-APPLICABLE' }
} elseif ($ToneAnalysisSkipSeconds -eq 0 -or $AllowInitialSilenceFrames -gt 0) {
    Get-ToneStartupDisposition -ToneAnalysis $toneReport -SteadyToneAnalysis $toneSteadyReport `
        -AllowInitialSilenceFrames $AllowInitialSilenceFrames
} elseif ($toneExit -eq 0) {
    [ordered]@{ disposition = 'PASS-STARTUP-EXCLUDED' }
} else {
    [ordered]@{ disposition = 'FAIL'; reason = 'tone_analysis_failed' }
}
$toneQualificationOutcome = if ([string]$toneStartupDisposition.disposition -like 'PASS*') { 'PASS' }
    elseif ($toneStartupDisposition.disposition -eq 'INCONCLUSIVE') { 'INCONCLUSIVE' }
    else { 'FAIL' }

if ($null -ne $play) {
    $play.WaitForExit(15000) | Out-Null
    if (!$play.HasExited) { Stop-Process -Id $play.Id -Force }
}
$externalPlaybackStillRunningAfterCapture = if ($ExternalPlaybackProcessId -gt 0) {
    $null -ne (Get-Process -Id $ExternalPlaybackProcessId -ErrorAction SilentlyContinue)
} else { $null }
$sourceHid.WaitForExit(15000) | Out-Null
$sinkHid.WaitForExit(15000) | Out-Null
if (!$sourceHid.HasExited) { Stop-Process -Id $sourceHid.Id -Force }
if (!$sinkHid.HasExited) { Stop-Process -Id $sinkHid.Id -Force }
if ($null -ne $sourceFeatureProbe) {
    $sourceFeatureProbe.WaitForExit(15000) | Out-Null
    if (!$sourceFeatureProbe.HasExited) { Stop-Process -Id $sourceFeatureProbe.Id -Force }
}
if ($null -ne $sinkFeatureProbe) {
    $sinkFeatureProbe.WaitForExit(15000) | Out-Null
    if (!$sinkFeatureProbe.HasExited) { Stop-Process -Id $sinkFeatureProbe.Id -Force }
}

$sourceStatus = $null
$sinkStatus = $null
$sourceFeatureStatus = $null
$sinkFeatureStatus = $null
if (Test-Path $sourceHidOut) { try { $sourceStatus = Get-Content $sourceHidOut -Raw | ConvertFrom-Json } catch {} }
if (Test-Path $sinkHidOut) { try { $sinkStatus = Get-Content $sinkHidOut -Raw | ConvertFrom-Json } catch {} }
if (Test-Path $sourceFeatureOut) { try { $sourceFeatureStatus = Get-Content $sourceFeatureOut -Raw | ConvertFrom-Json } catch {} }
if (Test-Path $sinkFeatureOut) { try { $sinkFeatureStatus = Get-Content $sinkFeatureOut -Raw | ConvertFrom-Json } catch {} }
if ($null -eq $sourceFeatureStatus -and (Test-Path $sourceFeatureErr)) {
    try { $sourceFeatureStatus = Get-Content $sourceFeatureErr -Raw | ConvertFrom-Json } catch {}
}
if ($null -eq $sinkFeatureStatus -and (Test-Path $sinkFeatureErr)) {
    try { $sinkFeatureStatus = Get-Content $sinkFeatureErr -Raw | ConvertFrom-Json } catch {}
}
$wifiPeerCorrelation = if ($RequireWifiDiagnostics) {
    $correlationTool = Join-Path $PSScriptRoot '..\tools\wifi_feature_correlation.py'
    $correlationLines = & python $correlationTool --source $sourceFeaturePath --sink $sinkFeaturePath
    if ($LASTEXITCODE -eq 0) {
        try { ($correlationLines -join "`n") | ConvertFrom-Json } catch {
            [ordered]@{ outcome = 'INCONCLUSIVE'; reason = 'Wi-Fi correlation result was not valid JSON.' }
        }
    } else {
        [ordered]@{ outcome = 'INCONCLUSIVE'; reason = "Wi-Fi correlation helper exited with code $LASTEXITCODE." }
    }
} else {
    [ordered]@{ outcome = 'NOT-RUN'; reason = 'Wi-Fi Feature probes were not requested.' }
}
$wifiDiagnosticsOutcome = if (!$RequireWifiDiagnostics) {
    'NOT-RUN'
} elseif ($null -eq $sourceFeatureStatus -or $null -eq $sinkFeatureStatus) {
    'INCONCLUSIVE'
} elseif ($sourceFeatureStatus.outcome -eq 'FAIL' -or $sinkFeatureStatus.outcome -eq 'FAIL' -or
    $sourceFeatureStatus.wifiProbeOutcome -eq 'FAIL' -or $sinkFeatureStatus.wifiProbeOutcome -eq 'FAIL' -or
    $wifiPeerCorrelation.outcome -eq 'FAIL') {
    'FAIL'
} elseif ($sourceFeatureStatus.outcome -eq 'PASS' -and $sinkFeatureStatus.outcome -eq 'PASS' -and
    $sourceFeatureStatus.wifiProbeOutcome -eq 'PASS' -and $sinkFeatureStatus.wifiProbeOutcome -eq 'PASS' -and
    $wifiPeerCorrelation.outcome -eq 'PASS') {
    'PASS'
} else {
    'INCONCLUSIVE'
}
$audioDiagnosticsOutcome = if (!$CaptureAudioDiagnostics) {
    'NOT-RUN'
} elseif ($null -eq $sinkFeatureStatus) {
    'INCONCLUSIVE'
} else {
    [string]$sinkFeatureStatus.audioDiagnosticsOutcome
}
$audioStartupDiagnosticsOutcome = if (!$CaptureAudioDiagnostics) {
    'NOT-RUN'
} elseif ($null -eq $sinkFeatureStatus) {
    'INCONCLUSIVE'
} else {
    [string]$sinkFeatureStatus.audioStartupDiagnosticsOutcome
}
$usbTransportDiagnosticsOutcome = if (!$CaptureUsbTransportDiagnostics) {
    'NOT-RUN'
} elseif ($null -eq $sinkFeatureStatus) {
    'INCONCLUSIVE'
} else {
    [string]$sinkFeatureStatus.usbTransportDiagnosticsOutcome
}
$sourceCounters = $sourceStatus.counterDeltas
$sinkCounters = $sinkStatus.counterDeltas
$sourceWindow = $null
$sinkWindow = $null
$sourceSteadyStateWindow = $null
$sinkSteadyStateWindow = $null
$audioStartupDiagnosticsWindow = $null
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
    if ($CaptureAudioDiagnostics -and $audioStartupDiagnosticsOutcome -eq 'PASS') {
        $audioStartupDiagnosticsWindow = Get-AudioStartupDiagnosticsWindow -LogPath $sinkFeaturePath `
            -StartUtc ([DateTimeOffset]$captureReport.streamStartedUtc) `
            -EndUtc ([DateTimeOffset]$captureReport.streamStoppedUtc) `
            -ExpectedTargetFrames $ExpectedTargetFrames
    }
}
$sourceWindowCounters = $sourceWindow.counterDeltas
$sinkWindowCounters = $sinkWindow.counterDeltas
$sourceSteadyCounters = $sourceSteadyStateWindow.counterDeltas
$sinkSteadyCounters = $sinkSteadyStateWindow.counterDeltas
$sourceStartupUnderflow = if ($null -ne $sourceWindowCounters -and $null -ne $sourceSteadyCounters) {
    Get-FirmwareStartupUnderflowDisposition $sourceWindowCounters.txSourceUnderflow $sourceSteadyCounters.txSourceUnderflow
} else { [ordered]@{ disposition = 'INCONCLUSIVE'; fullWindowFrames = $null; steadyStateFrames = $null; allowanceFrames = 480 } }
$sinkStartupUnderflow = if ($null -ne $sinkWindowCounters -and $null -ne $sinkSteadyCounters -and
    $CaptureAudioDiagnostics -and $audioStartupDiagnosticsOutcome -eq 'PASS' -and
    $null -ne $audioStartupDiagnosticsWindow -and $audioStartupDiagnosticsWindow.outcome -eq 'PASS') {
    Get-FirmwareStartupPrefillDisposition `
        -FullWindowFrames $sinkWindowCounters.rxUsbUnderflow `
        -SteadyStateFrames $sinkSteadyCounters.rxUsbUnderflow `
        -PrefillWaitFrames $audioStartupDiagnosticsWindow.prefillWaitFrames `
        -HardUnderflowFrames $audioStartupDiagnosticsWindow.hardUnderflowFrames `
        -TargetFrames $audioStartupDiagnosticsWindow.targetFrames `
        -ExpectedTargetFrames $ExpectedTargetFrames `
        -SessionResetSilenceFrames $audioStartupDiagnosticsWindow.sessionResetSilenceFrames `
        -SessionResetSilenceEvents $audioStartupDiagnosticsWindow.sessionResetSilenceEvents `
        -PrefillWaitEvents $audioStartupDiagnosticsWindow.prefillWaitEvents `
        -SessionResetSilenceAtStart $audioStartupDiagnosticsWindow.sessionResetSilenceAtStart `
        -CallbackFrames $audioStartupDiagnosticsWindow.callbackFrames `
        -PrefillWaitOffsetFromStartMilliseconds $audioStartupDiagnosticsWindow.prefillWaitOffsetFromStartMilliseconds `
        -SessionResetSilenceOffsetFromStartMilliseconds $audioStartupDiagnosticsWindow.sessionResetSilenceOffsetFromStartMilliseconds `
        -CounterWindowStartAgeMilliseconds $sinkWindow.startBoundaryAgeMilliseconds `
        -CounterWindowEndAgeMilliseconds $sinkWindow.endBoundaryAgeMilliseconds `
        -CaptureDurationMilliseconds (([DateTimeOffset]$captureReport.streamStoppedUtc - `
            [DateTimeOffset]$captureReport.streamStartedUtc).TotalMilliseconds)
} elseif ($null -ne $sinkWindowCounters -and $null -ne $sinkSteadyCounters -and
    $null -ne $audioStartupDiagnosticsWindow -and $audioStartupDiagnosticsWindow.outcome -eq 'FAIL') {
    [ordered]@{
        disposition = 'FAIL'
        fullWindowFrames = $sinkWindowCounters.rxUsbUnderflow
        steadyStateFrames = $sinkSteadyCounters.rxUsbUnderflow
        reason = 'audio_startup_diagnostics_policy_failed'
        audioStartupDiagnosticsReasons = @($audioStartupDiagnosticsWindow.reasons)
    }
} elseif ($null -ne $sinkWindowCounters -and $null -ne $sinkSteadyCounters -and
    (!$CaptureAudioDiagnostics -or $audioStartupDiagnosticsOutcome -eq 'NOT-SUPPORTED')) {
    Get-FirmwareStartupUnderflowDisposition $sinkWindowCounters.rxUsbUnderflow $sinkSteadyCounters.rxUsbUnderflow
} else {
    [ordered]@{
        disposition = 'INCONCLUSIVE'
        fullWindowFrames = if ($null -ne $sinkWindowCounters) { $sinkWindowCounters.rxUsbUnderflow } else { $null }
        steadyStateFrames = if ($null -ne $sinkSteadyCounters) { $sinkSteadyCounters.rxUsbUnderflow } else { $null }
        reason = if ($null -eq $audioStartupDiagnosticsWindow) { 'audio_startup_diagnostics_missing' } else { $audioStartupDiagnosticsWindow.outcome }
    }
}
$sourceClean = $null -ne $sourceWindowCounters -and $sourceWindow.outcome -eq 'PASS' -and
    $sourceStatus.outcome -eq 'PASS' -and $sourceStatus.role -eq 'source' -and
    $sourceStatus.reportVersion -eq 2 -and $sourceCounters.txPeerAssociated -and $sourceWindowCounters.txDatagrams -gt 0 -and
    $sourceWindowCounters.txRingDropped -eq 0 -and $sourceStartupUnderflow.disposition -in @('NOT-OBSERVED','ACCEPTED-STARTUP-EVENT') -and
    $sourceWindowCounters.txSendErrors -eq 0 -and $sourceWindowCounters.txSendWouldBlock -eq 0 -and
    $sourceWindowCounters.txSendNoBuffer -eq 0 -and $sourceWindowCounters.txSendOtherErrors -eq 0 -and
    $sourceWindowCounters.txPeerJoinEvents -eq 0 -and $sourceWindowCounters.txPeerLeaveEvents -eq 0
$sinkPacketCountersClean = $null -ne $sinkWindowCounters -and $sinkWindow.outcome -eq 'PASS' -and
    $sinkStatus.outcome -eq 'PASS' -and $sinkStatus.role -eq 'sink' -and $sinkStatus.reportVersion -eq 2 -and
    $sinkWindowCounters.rxDatagrams -gt 0 -and $sinkWindowCounters.rxAccepted -gt 0 -and
    $sinkWindowCounters.rxBadDatagrams -eq 0 -and $sinkWindowCounters.rxMissingPackets -eq 0 -and
    $sinkWindowCounters.rxRingDropped -eq 0 -and
    $sinkWindowCounters.rxFuturePackets -eq 0 -and $sinkWindowCounters.rxStalePackets -eq 0 -and
    $sinkWindowCounters.rxDuplicatePackets -eq 0 -and $sinkWindowCounters.rxFrameDiscontinuities -eq 0 -and
    $sinkWindowCounters.rxSequenceResyncs -eq 0 -and $sinkWindowCounters.rxSessionResets -eq 0
$sinkStartupAccepted = $sinkStartupUnderflow.disposition -in @('NOT-OBSERVED','ACCEPTED-STARTUP-EVENT','ACCEPTED-STARTUP-PREFILL','ACCEPTED-STARTUP-RESET-PREFILL','ACCEPTED-STARTUP-RESET-SILENCE')
$sinkClean = $sinkPacketCountersClean -and $sinkStartupAccepted
$signalPass = if ($Signal -eq 'tone') { $toneQualificationOutcome -eq 'PASS' } else {
    $captureReport.sequenceOracle.outcome -eq 'PASS' -and
        ($captureReport.strictOutcome -eq 'PASS' -or
            $startupDiscontinuityDisposition -eq 'ACCEPTED-STARTUP-EVENT')
}
$captureAccepted = $captureExitCode -eq 0 -or
    ($startupDiscontinuityDisposition -eq 'ACCEPTED-STARTUP-EVENT' -and
        $captureReport.recordingDisposition -eq 'PASS' -and $signalPass)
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
} elseif ($ExternalPlaybackProcessId -gt 0 -and
    (!$externalPlaybackRunningAtCaptureStart -or !$externalPlaybackStillRunningAfterCapture)) {
    'INCONCLUSIVE'
} elseif (!$captureAccepted -or !$signalPass -or !$sourceClean -or !$sinkPacketCountersClean -or
    $sinkStartupUnderflow.disposition -eq 'FAIL') {
    'FAIL'
} elseif ($wifiDiagnosticsOutcome -eq 'FAIL') {
    'FAIL'
} elseif ($wifiDiagnosticsOutcome -eq 'INCONCLUSIVE') {
    'INCONCLUSIVE'
} elseif ($sinkStartupUnderflow.disposition -eq 'INCONCLUSIVE') {
    'INCONCLUSIVE'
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
    declaredExpectedTargetFrames = $ExpectedTargetFrames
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
    wifiDiagnosticsRequired = [bool]$RequireWifiDiagnostics
    audioDiagnosticsRequested = [bool]$CaptureAudioDiagnostics
    audioDiagnosticsOutcome = $audioDiagnosticsOutcome
    audioDiagnosticsReportCount = if ($null -ne $sinkFeatureStatus) { $sinkFeatureStatus.audioDiagnosticsReportCount } else { $null }
    audioDiagnosticsLastSample = if ($null -ne $sinkFeatureStatus) { $sinkFeatureStatus.audioDiagnosticsLastSample } else { $null }
    audioStartupDiagnosticsOutcome = $audioStartupDiagnosticsOutcome
    usbTransportDiagnosticsRequested = [bool]$CaptureUsbTransportDiagnostics
    usbTransportDiagnosticsOutcome = $usbTransportDiagnosticsOutcome
    usbTransportDiagnosticsReportCount = if ($null -ne $sinkFeatureStatus) { $sinkFeatureStatus.usbTransportDiagnosticsReportCount } else { $null }
    usbTransportDiagnosticsFirstSample = if ($null -ne $sinkFeatureStatus) { $sinkFeatureStatus.usbTransportDiagnosticsFirstSample } else { $null }
    usbTransportDiagnosticsLastSample = if ($null -ne $sinkFeatureStatus) { $sinkFeatureStatus.usbTransportDiagnosticsLastSample } else { $null }
    usbTransportDiagnosticsCounterDeltas = if ($null -ne $sinkFeatureStatus) { $sinkFeatureStatus.usbTransportDiagnosticsCounterDeltas } else { $null }
    underflowTraceRequested = [bool]$CaptureUnderflowTrace
    underflowTraceOutcome = if (!$CaptureUnderflowTrace) { 'NOT-RUN' } elseif ($null -ne $sinkFeatureStatus) { $sinkFeatureStatus.underflowTraceOutcome } else { 'INCONCLUSIVE' }
    underflowTraceReportCount = if ($null -ne $sinkFeatureStatus) { $sinkFeatureStatus.underflowTraceReportCount } else { $null }
    underflowTraceLastSample = if ($null -ne $sinkFeatureStatus) { $sinkFeatureStatus.underflowTraceLastSample } else { $null }
    audioStartupPreStartBaseline = if ($null -ne $audioStartupPreStartSample) {
        [ordered]@{
            outcome = 'PASS'
            observedUtc = $audioStartupPreStartSample.observedUtc
            reportVersion = $audioStartupPreStartSample.reportVersion
            role = $audioStartupPreStartSample.role
            streamStartGeneration = $audioStartupPreStartSample.streamStartGeneration
            streamActive = $audioStartupPreStartSample.streamActive
            asrcPrimed = $audioStartupPreStartSample.asrcPrimed
        }
    } elseif ($CaptureAudioDiagnostics) {
        [ordered]@{ outcome = 'INCONCLUSIVE'; reason = 'no_pre_start_report6_feature_sample' }
    } else { [ordered]@{ outcome = 'NOT-RUN' } }
    audioStartupDiagnosticsFirstSample = if ($null -ne $sinkFeatureStatus) { $sinkFeatureStatus.audioStartupDiagnosticsFirstSample } else { $null }
    audioStartupDiagnosticsLastSample = if ($null -ne $sinkFeatureStatus) { $sinkFeatureStatus.audioStartupDiagnosticsLastSample } else { $null }
    audioStartupDiagnosticsWindow = $audioStartupDiagnosticsWindow
    wifiDiagnosticsOutcome = $wifiDiagnosticsOutcome
    sourceWifiDiagnosticsFeatureVerified = [bool]$sourceWifiFeatureVerified
    sinkWifiDiagnosticsFeatureVerified = [bool]$sinkWifiFeatureVerified
    sourceWifiDiagnosticsFeatureCandidateCount = $diagnosticSourceRoots.Count
    sinkWifiDiagnosticsFeatureCandidateCount = $diagnosticSinkRoots.Count
    usbRootIdsOmitted = $true
    signal = $Signal
    sourceSignal = if ($Signal -eq 'tone') { "$ToneFrequency Hz, $([math]::Round($Amplitude * 100, 1))% peak, diagnostic signal; not for speaker monitoring" } else { 'Full-range PR28-compatible 24-bit frame index plus CRC-8 diagnostic; DO-NOT-MONITOR audibly' }
    toneFrequencyHz = if ($Signal -eq 'tone') { $ToneFrequency } else { $null }
    toneAnalysisSkipSeconds = if ($Signal -eq 'tone') { $ToneAnalysisSkipSeconds } else { $null }
    sourceAmplitudePeak = if ($Signal -eq 'tone') { $Amplitude } else { $null }
    sourcePlaybackDurationSeconds = if ($ExternalPlaybackProcessId -gt 0) { $null } else { $toneSeconds }
    externalPlaybackProcessId = if ($ExternalPlaybackProcessId -gt 0) { $ExternalPlaybackProcessId } else { $null }
    externalPlaybackRunningAtCaptureStart = $externalPlaybackRunningAtCaptureStart
    externalPlaybackStillRunningAfterCapture = $externalPlaybackStillRunningAfterCapture
    captureExitCode = $captureExitCode
    captureProcessExited = [bool]$captureProcessExited
    captureRecordingDisposition = $captureReport.recordingDisposition
    captureStrictOutcome = $captureReport.strictOutcome
    captureStrictOutcomeReasons = $captureReport.strictOutcomeReasons
    captureAcceptancePolicy = [ordered]@{
        startupDiscontinuityDisposition = $startupDiscontinuityDisposition
        allowanceMilliseconds = $startupDiscontinuityAssessment.allowanceMilliseconds
        acceptedEvent = $startupDiscontinuityAssessment.event
        rule = 'A sole WASAPI DATA_DISCONTINUITY on packet 1 within the declared startup interval may be classified as startup only when frame count, signal/oracle, device positions, timestamps, silence, buffers and host servicing are otherwise clean. The raw strict recorder verdict and event remain in this receipt.'
    }
    hostContinuityClean = $hostContinuityClean
    hostContinuityFailures = $hostContinuityFailures
    hostCapturedFrames = $captureReport.capturedFrames
    hostDevicePositionDiscontinuityCount = $captureReport.devicePositionDiscontinuityCount
    hostDevicePositionGapFrames = $captureReport.devicePositionGapFrames
    hostDevicePositionOverlapFrames = $captureReport.devicePositionOverlapFrames
    hostSilentPacketCount = $captureReport.silentPacketCount
    hostDiscontinuityPacketCount = $captureReport.discontinuityPacketCount
    hostTimestampErrorPacketCount = $captureReport.timestampErrorPacketCount
    hostBufferErrorCount = $captureReport.bufferErrorCount
    hostEventTimeoutCount = $captureReport.eventTimeoutCount
    hostServiceDeadlineMissCount = $captureReport.hostServiceDeadlineMissCount
    captureImplementation = $resolvedCaptureImplementation
    hostContinuityMeasurement = if ($resolvedCaptureImplementation -eq 'direct-client') { 'Direct WASAPI device-position and buffer accounting' } else { 'NOT-MEASURED: NAudio shared event path exposes no device-position continuity counter' }
    toneExitCode = $toneExit
    toneAnalysis = $toneReport
    toneSteadyExitCode = $toneSteadyExit
    toneSteadyAnalysis = $toneSteadyReport
    toneStartupDisposition = $toneStartupDisposition
    toneQualificationOutcome = $toneQualificationOutcome
    sourceHid = $sourceStatus
    sinkHid = $sinkStatus
    sourceFeatureProbe = $sourceFeatureStatus
    sourceFeatureProbeWindow = if ($RequireWifiDiagnostics) { 'Concurrent with playback and capture; uses the same ephemeral identifier-pseudonym salt as the Sink probe. GET_FEATURE telemetry is diagnostic only, not proof of audio continuity.' } else { 'NOT-RUN' }
    sinkFeatureProbe = $sinkFeatureStatus
    sinkFeatureProbeWindow = if ($RequireWifiDiagnostics) { 'Concurrent with playback and capture; includes startup and post-capture HID service time. Feature GET telemetry is diagnostic only, not proof of audio continuity.' } else { 'NOT-RUN' }
    wifiPeerCorrelation = $wifiPeerCorrelation
    sourceHidCaptureWindow = $sourceWindow
    sinkHidCaptureWindow = $sinkWindow
    steadyStateAnalysis = [ordered]@{
        outcome = $steadyStateOutcome
        warmupMilliseconds = $steadyStateWarmupMs
        interpretation = 'Separate post-startup continuity window. Full-window counters and strict recorder details remain in the receipt; the only startup exceptions are explicit, bounded and reported separately.'
        sourceCountersClean = [bool]$sourceSteadyClean
        sinkCountersClean = [bool]$sinkSteadyClean
        sourceWindow = $sourceSteadyStateWindow
        sinkWindow = $sinkSteadyStateWindow
    }
    firmwareStartupEvents = [ordered]@{
        sourceUnderflow = $sourceStartupUnderflow
        sinkUsbUnderflow = $sinkStartupUnderflow
        rawUnderflowFramesRemainVisible = $true
        rule = if ($sinkStartupUnderflow.disposition -eq 'ACCEPTED-STARTUP-RESET-PREFILL') {
            'The fixed 48 kHz profile may report one 480-frame session-reset silence only when report 6 places that event within -100 to +250 ms of stream start, and up to 960 additional unprimed ASRC-prefill frames. Hard underflow and post-250-ms underflow must be zero; classified totals must equal the raw status counter. Tone, host continuity, Wi-Fi and packet integrity gates still apply.'
        } elseif ($sinkStartupUnderflow.disposition -eq 'ACCEPTED-STARTUP-RESET-SILENCE') {
            'The fixed 48 kHz profile may report one 480-frame session-reset silence only when report 6 places that event within -100 to +250 ms of stream start. Hard underflow and post-250-ms underflow must be zero; classified totals must equal the raw status counter. Tone, host continuity, Wi-Fi and packet integrity gates still apply.'
        } elseif ($sinkStartupUnderflow.disposition -eq 'ACCEPTED-STARTUP-PREFILL') {
            'The fixed 48 kHz profile may report up to its 960-frame ASRC target as startup prefill silence when report 6 classifies all those frames as unprimed-wait, hard underflow is zero, the total matches the independent status counter, and the post-250-ms underflow window is zero. Tone, host continuity, Wi-Fi and packet integrity gates still apply.'
        } else {
            'Legacy profiles may accept at most one 480-frame callback underflow only when the full-window count is within allowance and the post-250-ms count is zero; profiles with report 6 separate ASRC prefill from hard underflow. Raw full and steady-state counts remain visible.'
        }
    }
    sourceCountersClean = [bool]$sourceClean
    sinkPacketCountersClean = [bool]$sinkPacketCountersClean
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

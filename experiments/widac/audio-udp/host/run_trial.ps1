param(
    [Parameter(Mandatory = $true)][string]$SourceDeviceId,
    [Parameter(Mandatory = $true)][string]$SinkDeviceId,
    [ValidateRange(10, 1800)][int]$Seconds = 30,
    [ValidateRange(3, 250)][int]$BufferMs = 40,
    [string]$EvidenceDirectory = (Join-Path 'C:\cyd-diviner\widac-evidence' (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
)

$ErrorActionPreference = 'Stop'
$player = Join-Path $PSScriptRoot 'bin\Release\net8.0-windows\WiDACHost.dll'
$capture = Join-Path $PSScriptRoot '..\host-capture\bin\Release\net8.0-windows\UsbAudioCapture.dll'
if (!(Test-Path $player) -or !(Test-Path $capture)) { throw 'Build both Windows host utilities before running a physical trial.' }
New-Item -ItemType Directory -Force -Path $EvidenceDirectory | Out-Null
$EvidenceDirectory = [IO.Path]::GetFullPath($EvidenceDirectory)

$endpointLines = & dotnet $player --list
if ($LASTEXITCODE -ne 0) { throw 'Unable to enumerate active Windows audio endpoints.' }
$endpoints = @($endpointLines | ForEach-Object { $_ | ConvertFrom-Json })
$source = @($endpoints | Where-Object { $_.id -eq $SourceDeviceId -and $_.flow -eq 'Render' -and $_.name -like '*WiDAC UDP Source*' })
$sink = @($endpoints | Where-Object { $_.id -eq $SinkDeviceId -and $_.flow -eq 'Capture' -and $_.name -like '*WiDAC UDP Sink*' })
if ($source.Count -ne 1 -or $sink.Count -ne 1) {
    [ordered]@{
        schema = 'widac-physical-trial-v1'; outcome = 'NOT-RUN';
        reason = 'The exact selected endpoints do not match the active WiDAC source render and sink capture roles.'
        endpoints = @($endpoints | Select-Object flow,name,sampleRate,channels)
    } | ConvertTo-Json -Depth 5 | Write-Output
    exit 3
}

$toneSeconds = $Seconds + 10
$sourceWav = Join-Path $EvidenceDirectory 'source-tone.wav'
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

function Start-DotnetProcess([string[]]$arguments, [string]$stdoutPath, [string]$stderrPath) {
    $quoted = @($arguments | ForEach-Object { '"' + $_.Replace('"', '\"') + '"' }) -join ' '
    Start-Process -FilePath 'dotnet' -ArgumentList $quoted -NoNewWindow -PassThru -RedirectStandardOutput $stdoutPath -RedirectStandardError $stderrPath
}

& dotnet $player --generate-tone --wav $sourceWav --seconds $toneSeconds --frequency 997 --amplitude 0.1 | Set-Content (Join-Path $EvidenceDirectory 'source-generation.json')
if ($LASTEXITCODE -ne 0) { throw 'The deterministic low-level source tone could not be generated.' }

$hidDuration = $toneSeconds + 4
$sourceHid = Start-DotnetProcess -arguments @($player,'--hid-capture','--product-contains','Source','--seconds',"$hidDuration",'--output',$sourceHidPath) -stdoutPath $sourceHidOut -stderrPath $sourceHidErr
$sinkHid = Start-DotnetProcess -arguments @($player,'--hid-capture','--product-contains','Sink','--seconds',"$hidDuration",'--output',$sinkHidPath) -stdoutPath $sinkHidOut -stderrPath $sinkHidErr
$play = Start-DotnetProcess -arguments @($player,'--play','--device-id',$SourceDeviceId,'--expect-name','WiDAC UDP Source','--wav',$sourceWav,'--ready-file',$readyFile,'--buffer-ms',"$BufferMs") -stdoutPath $playerOut -stderrPath $playerErr

$readyDeadline = (Get-Date).AddSeconds(20)
while (!(Test-Path $readyFile) -and (Get-Date) -lt $readyDeadline -and !$play.HasExited) { Start-Sleep -Milliseconds 100 }
if (!(Test-Path $readyFile)) {
    if (!$play.HasExited) { Stop-Process -Id $play.Id -Force }
    throw 'The source player did not reach its ready state.'
}
Start-Sleep -Seconds 2

$captureArgs = @($capture,'--device-id',$SinkDeviceId,'--mode','exclusive','--format','pcm16','--implementation','direct-client','--buffer-ms',"$BufferMs",'--seconds',"$Seconds",'--output',$captureWav,'--strict-continuity','true','--sequence-oracle','false')
$record = Start-DotnetProcess -arguments $captureArgs -stdoutPath $captureOut -stderrPath $captureErr
$record.WaitForExit()
$captureExit = $record.ExitCode

$toneReport = $null
$toneExit = 3
if (Test-Path $captureWav) {
    & dotnet $player --analyze-tone --wav $captureWav --frequency 997 --window-ms 20 --skip-seconds 0.1 | Set-Content (Join-Path $EvidenceDirectory 'tone-analysis.json')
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
$sourceClean = $null -ne $sourceCounters -and $sourceStatus.outcome -eq 'PASS' -and $sourceStatus.role -eq 'source' -and
    $sourceCounters.txRingDropped -eq 0 -and $sourceCounters.txSourceUnderflow -eq 0 -and $sourceCounters.txSendErrors -eq 0
$sinkClean = $null -ne $sinkCounters -and $sinkStatus.outcome -eq 'PASS' -and $sinkStatus.role -eq 'sink' -and
    $sinkCounters.rxDatagrams -gt 0 -and $sinkCounters.rxBadDatagrams -eq 0 -and
    $sinkCounters.rxMissingPackets -eq 0 -and $sinkCounters.rxUsbUnderflow -eq 0 -and $sinkCounters.rxRingDropped -eq 0
$outcome = if ($captureExit -eq 0 -and $toneExit -eq 0 -and $sourceClean -and $sinkClean) { 'PASS' } else { 'FAIL' }

$receipt = [ordered]@{
    schema = 'widac-physical-trial-v1'
    outcome = $outcome
    evidenceClass = 'PHYSICAL-HOST-AND-FIRMWARE'
    durationSeconds = $Seconds
    mode = 'WASAPI exclusive PCM16 stereo 48 kHz'
    bufferRequestMs = $BufferMs
    sourceEndpointName = $source[0].name
    sinkEndpointName = $sink[0].name
    endpointIdsOmitted = $true
    sourceTone = '997 Hz, 10% peak, diagnostic signal; not for speaker monitoring'
    captureExitCode = $captureExit
    toneExitCode = $toneExit
    toneAnalysis = $toneReport
    sourceHid = $sourceStatus
    sinkHid = $sinkStatus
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

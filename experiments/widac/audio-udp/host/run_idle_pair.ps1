param(
    [ValidateRange(5, 3600)][int]$Seconds = 60,
    [Parameter(Mandatory = $true)][string]$EvidenceDirectory,
    [Parameter(Mandatory = $true)][ValidatePattern('^[0-9a-fA-F]{64}$')][string]$SourceFirmwareSha256,
    [Parameter(Mandatory = $true)][ValidatePattern('^[0-9a-fA-F]{64}$')][string]$SinkFirmwareSha256
)

$ErrorActionPreference = 'Stop'
$player = Join-Path $PSScriptRoot 'bin\Release\net8.0-windows\WiDACHost.dll'
if (!(Test-Path $player)) { throw 'Build WiDACHost before starting a paired idle capture.' }
New-Item -ItemType Directory -Force -Path $EvidenceDirectory | Out-Null
$EvidenceDirectory = [IO.Path]::GetFullPath($EvidenceDirectory)

function Start-HidCapture([string]$role) {
    $fileRole = $role.ToLowerInvariant()
    $outputPath = Join-Path $EvidenceDirectory "$fileRole-hid.jsonl"
    $stdoutPath = Join-Path $EvidenceDirectory "$fileRole-summary.json"
    $stderrPath = Join-Path $EvidenceDirectory "$fileRole.stderr.txt"
    $arguments = @($player, '--hid-capture', '--product-contains', $role,
        '--seconds', "$Seconds", '--output', $outputPath)
    $quoted = @($arguments | ForEach-Object { '"' + $_.Replace('"', '\"') + '"' }) -join ' '
    $process = Start-Process -FilePath 'dotnet' -ArgumentList $quoted -WindowStyle Hidden -PassThru `
        -RedirectStandardOutput $stdoutPath -RedirectStandardError $stderrPath
    return @{ Process = $process; Output = $stdoutPath; Raw = $outputPath }
}

$startedUtc = [DateTimeOffset]::UtcNow
$source = Start-HidCapture 'Source'
$sink = Start-HidCapture 'Sink'
$timeoutMs = ($Seconds + 15) * 1000
foreach ($capture in @($source, $sink)) {
    if (!$capture.Process.WaitForExit($timeoutMs)) {
        Stop-Process -Id $capture.Process.Id -Force -ErrorAction SilentlyContinue
        throw 'A HID capture process exceeded its bounded run time.'
    }
}
$sourceSummary = Get-Content $source.Output -Raw | ConvertFrom-Json
$sinkSummary = Get-Content $sink.Output -Raw | ConvertFrom-Json

$sourceCounters = $sourceSummary.counterDeltas
$sinkCounters = $sinkSummary.counterDeltas
$sourceClean = $sourceSummary.outcome -eq 'PASS' -and $sourceSummary.role -eq 'source' -and
    $sourceSummary.reportVersion -eq 2 -and $sourceSummary.inputTimeouts -eq 0 -and
    $sourceSummary.malformedReports -eq 0 -and $sourceSummary.statusSequenceGaps -eq 0 -and
    $sourceCounters.txPeerAssociated -and $sourceCounters.txDatagrams -gt 0 -and
    $sourceCounters.txSendErrors -eq 0 -and $sourceCounters.txRingDropped -eq 0 -and
    $sourceCounters.txSourceUnderflow -eq 0
$sinkClean = $sinkSummary.outcome -eq 'PASS' -and $sinkSummary.role -eq 'sink' -and
    $sinkSummary.reportVersion -eq 2 -and $sinkSummary.inputTimeouts -eq 0 -and
    $sinkSummary.malformedReports -eq 0 -and $sinkSummary.statusSequenceGaps -eq 0 -and
    $sinkCounters.rxDatagrams -gt 0 -and $sinkCounters.rxAccepted -gt 0 -and
    $sinkCounters.rxBadDatagrams -eq 0 -and $sinkCounters.rxMissingPackets -eq 0 -and
    $sinkCounters.rxFuturePackets -eq 0 -and $sinkCounters.rxStalePackets -eq 0 -and
    $sinkCounters.rxDuplicatePackets -eq 0 -and $sinkCounters.rxFrameDiscontinuities -eq 0 -and
    $sinkCounters.rxSequenceResyncs -eq 0 -and $sinkCounters.rxSessionResets -eq 0
$outcome = if ($sourceClean -and $sinkClean) { 'PASS' } else { 'FAIL' }

$receipt = [ordered]@{
    schema = 'widac-paired-idle-physical-receipt-v1'
    outcome = $outcome
    evidenceClass = 'PHYSICAL-HID-AND-FIRMWARE'
    startedUtc = $startedUtc.ToString('o')
    durationSeconds = $Seconds
    workload = 'No WASAPI playback or capture; the transmitter emits idle packets while both role HID streams are read concurrently.'
    sourceFirmwareSha256 = $SourceFirmwareSha256.ToLowerInvariant()
    sinkFirmwareSha256 = $SinkFirmwareSha256.ToLowerInvariant()
    sourceClean = [bool]$sourceClean
    sinkClean = [bool]$sinkClean
    sourceHid = $sourceSummary
    sinkHid = $sinkSummary
    sourceRawSha256 = (Get-FileHash -LiteralPath $source.Raw -Algorithm SHA256).Hash.ToLowerInvariant()
    sinkRawSha256 = (Get-FileHash -LiteralPath $sink.Raw -Algorithm SHA256).Hash.ToLowerInvariant()
    noWasapiEndpointsOpened = $true
}
$receipt | ConvertTo-Json -Depth 8 | Set-Content -Encoding utf8 (Join-Path $EvidenceDirectory 'paired-idle-receipt.json')
$receipt | ConvertTo-Json -Depth 8 | Write-Output
if ($outcome -eq 'PASS') { exit 0 }
exit 4

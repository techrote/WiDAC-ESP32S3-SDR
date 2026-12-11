param(
    [Parameter(Mandatory=$true)][string]$SourceRenderId,
    [Parameter(Mandatory=$true)][string]$SourceCaptureId,
    [Parameter(Mandatory=$true)][string]$SinkRenderId,
    [Parameter(Mandatory=$true)][string]$SinkCaptureId,
    [Parameter(Mandatory=$true)][string]$SourceBuildReceipt,
    [Parameter(Mandatory=$true)][string]$SinkBuildReceipt,
    [Parameter(Mandatory=$true)][string]$SourceInstallReceipt,
    [Parameter(Mandatory=$true)][string]$SinkInstallReceipt,
    [Parameter(Mandatory=$true)][string]$EvidenceDirectory,
    [ValidateRange(30,300)][int]$Seconds=30,
    [ValidateRange(3,250)][int]$BufferMs=40,
    [switch]$InspectOnly
)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 'TrialStartupPolicy.ps1')
. (Join-Path $PSScriptRoot 'DuplexEvaluationPolicy.ps1')
if($env:OS -ne 'Windows_NT'){throw 'This physical evaluator requires Windows.'}
$player=Join-Path $PSScriptRoot 'bin/Release/net8.0-windows/WiDACHost.dll'
$capture=Join-Path $PSScriptRoot '../host-capture/bin/Release/net8.0-windows/UsbAudioCapture.dll'
foreach($path in @($player,$capture,$SourceBuildReceipt,$SinkBuildReceipt,$SourceInstallReceipt,$SinkInstallReceipt)){
    if(!(Test-Path -LiteralPath $path -PathType Leaf)){throw "Required file missing: $path"}
}
$builds=@{};$installs=@{}
foreach($pair in @(@('tx',$SourceBuildReceipt,$SourceInstallReceipt),@('rx',$SinkBuildReceipt,$SinkInstallReceipt))){
    $role=$pair[0];$builds[$role]=Get-Content -LiteralPath $pair[1] -Raw|ConvertFrom-Json
    $installs[$role]=Get-Content -LiteralPath $pair[2] -Raw|ConvertFrom-Json
    Assert-WiDACDuplexReceipt $builds[$role] $installs[$role] $role
    $app=Join-Path (Split-Path -Parent ([IO.Path]::GetFullPath($pair[1]))) $builds[$role].image
    if(!(Test-Path -LiteralPath $app) -or (Get-FileHash -LiteralPath $app -Algorithm SHA256).Hash.ToLowerInvariant() -ne $builds[$role].image_sha256){
        throw "Local application bytes do not match the $role build receipt."
    }
}
if($builds.tx.ap_channel -ne 13 -or $builds.tx.network_tag -ne 'R18-CH13' -or
    $builds.rx.network_tag -ne 'R18-CH13' -or $builds.tx.wifi_country_code -ne 'GB' -or $builds.rx.wifi_country_code -ne 'GB'){
    throw 'This finite campaign preserves the authenticated channel13/GB/R18-CH13 pair.'
}
function Get-WiDACCompositeRoot([string]$InstanceId){
    $current=$InstanceId
    for($depth=0;$depth -lt 8 -and $current;$depth++){
        if($current -match '^USB\\VID_303A&PID_82D0\\'){return $current.ToUpperInvariant()}
        try {$current=[string](Get-PnpDeviceProperty -InstanceId $current -KeyName 'DEVPKEY_Device_Parent' -ErrorAction Stop).Data}
        catch {return $null}
    }
    return $null
}
$endpointLines=& dotnet $player --list
if($LASTEXITCODE -ne 0){throw 'Windows endpoint enumeration failed.'}
$endpoints=@($endpointLines|ForEach-Object{$_|ConvertFrom-Json})
$ids=@{sourceRender=$SourceRenderId;sourceCapture=$SourceCaptureId;sinkRender=$SinkRenderId;sinkCapture=$SinkCaptureId}
$roots=@{}
foreach($id in $ids.Values){$roots[$id]=Get-WiDACCompositeRoot ("SWD\MMDEVAPI\"+$id)}
Add-Type -Path (Join-Path $PSScriptRoot 'bin/Release/net8.0-windows/HidSharp.dll')
$roles=@{};$hidInstances=@{}
foreach($device in [HidSharp.DeviceList]::Local.GetHidDevices(0x303A,0x82D0)){
    $name=[string]$device.GetProductName()
    $role=if($name -eq 'WiDAC UDP Source status'){'source'}elseif($name -eq 'WiDAC UDP Sink status'){'sink'}else{$null}
    if(!$role){continue}
    $path=[string]$device.DevicePath
    if(!$path.StartsWith('\\?\')){continue}
    $parts=$path.Substring(4).Split('#')
    if($parts.Count -lt 3){continue}
    $root=Get-WiDACCompositeRoot ("HID\"+$parts[1]+"\"+$parts[2])
    if(!$root -or $root -notin @($roots.Values)){continue}
    $stream=$null
    try {
        $featureLength=$device.GetMaxFeatureReportLength()
        Assert-WiDACDuplexFeatureCapacity $featureLength
        $stream=$device.Open();$report=New-Object byte[] $featureLength;$report[0]=4
        $stream.GetFeature($report)
        $expected=if($role -eq 'source'){1}else{2}
        if($report.Length -lt 57 -or $report[0] -ne 4 -or $report[1] -ne 1 -or $report[2] -ne $expected){throw 'Invalid role Feature4 response.'}
        if($roles.ContainsKey($root)){throw 'Ambiguous HID role for selected composite.'}
        $roles[$root]=$role
        $hidInstances[$root]="HID\"+$parts[1]+"\"+$parts[2]
    } finally {if($null -ne $stream){$stream.Dispose()}}
}
$selected=Assert-WiDACDuplexMapping $endpoints $roots $roles $ids
$EvidenceDirectory=[IO.Path]::GetFullPath($EvidenceDirectory)
if(Test-Path -LiteralPath $EvidenceDirectory){throw 'Evidence directory must be new.'}
New-Item -ItemType Directory -Path $EvidenceDirectory|Out-Null
$inputReceipts=@(Copy-WiDACDuplexReceiptFiles -EvidenceDirectory $EvidenceDirectory `
    -SourceBuildReceipt $SourceBuildReceipt -SinkBuildReceipt $SinkBuildReceipt `
    -SourceInstallReceipt $SourceInstallReceipt -SinkInstallReceipt $SinkInstallReceipt)
$receipt=[ordered]@{
    schema='widac-simultaneous-duplex-trial-v1';utc=[DateTimeOffset]::UtcNow.ToString('o')
    source_image_sha256=$builds.tx.image_sha256;sink_image_sha256=$builds.rx.image_sha256
    firmware_identity_basis='Supplied build and app-readback installation receipts; no flash read performed by this runner.'
    input_receipts=$inputReceipts
    endpoint_mapping_verified=$true;endpoint_ids_omitted=$true
    intended_seconds=$Seconds;wasapi_buffer_ms=$BufferMs
    forward_tone_hz=997;reverse_tone_hz=1499;amplitude=0.1
    microphone_prefill='Preserved by installed profile; full captured beginning retained.'
    physical_acceptance='HOLD';full_duplex_qualified=$false;inspect_only=[bool]$InspectOnly
}
$receiptPath=Join-Path $EvidenceDirectory 'duplex-receipt.json'
if($InspectOnly){$receipt.execution='NOT-RUN';$receipt|ConvertTo-Json -Depth 10|Set-Content -LiteralPath $receiptPath -Encoding utf8;exit 0}

function Quote-WindowsArgument([string]$Text){
    $escaped=[regex]::Replace($Text,'(\\*)"','$1$1\"')
    $escaped=[regex]::Replace($escaped,'(\\+)$','$1$1')
    return '"'+$escaped+'"'
}
$owned=[System.Collections.Generic.List[System.Diagnostics.Process]]::new()
function Start-OwnedDotnet([string[]]$Arguments,[string]$Name){
    $quoted=@($Arguments|ForEach-Object{Quote-WindowsArgument $_}) -join ' '
    $process=Start-Process -FilePath 'dotnet' -ArgumentList $quoted -PassThru -WindowStyle Hidden -RedirectStandardOutput (Join-Path $EvidenceDirectory ($Name+'.stdout.json')) -RedirectStandardError (Join-Path $EvidenceDirectory ($Name+'.stderr.txt'))
    $owned.Add($process)
    return $process
}
$failure=$null
try {
    foreach($lane in @(@('forward',997),@('reverse',1499))){
        $name=$lane[0];$wav=Join-Path $EvidenceDirectory ($name+'-source.wav')
        & dotnet $player --generate-tone --wav $wav --seconds ($Seconds+15) --frequency $lane[1] --amplitude 0.1 | Set-Content -LiteralPath (Join-Path $EvidenceDirectory ($name+'-generation.json'))
        if($LASTEXITCODE -ne 0){throw "Tone generation failed: $name"}
    }
    $renders=@(
        @('forward',$selected.sourceRender),
        @('reverse',$selected.sinkRender)
    )
    $players=@()
    foreach($lane in $renders){
        $name=$lane[0];$endpoint=$lane[1]
        $players += Start-OwnedDotnet @($player,'--play','--device-id',$endpoint.id,'--expect-name',$endpoint.name,
            '--wav',(Join-Path $EvidenceDirectory ($name+'-source.wav')),'--ready-file',(Join-Path $EvidenceDirectory ($name+'-ready.json')),
            '--buffer-ms',"$BufferMs") ($name+'-render')
    }
    $deadline=[DateTimeOffset]::UtcNow.AddSeconds(10)
    while(!(Test-Path -LiteralPath (Join-Path $EvidenceDirectory 'forward-ready.json')) -or !(Test-Path -LiteralPath (Join-Path $EvidenceDirectory 'reverse-ready.json'))){
        if([DateTimeOffset]::UtcNow -gt $deadline -or @($players|Where-Object{$_.HasExited}).Count){throw 'Both render processes did not prepare before the deadline.'}
        Start-Sleep -Milliseconds 50
    }
    # Existing player writes ready immediately before Play; retain a declared
    # source-only250ms settle. The complete capture beginning is still recorded.
    Start-Sleep -Milliseconds 250
    $receipt.source_ready_settle_ms=250
    foreach($board in @(@('source',$roots[$SourceRenderId]),@('sink',$roots[$SinkRenderId]))){
        Start-OwnedDotnet @($player,'--hid-capture','--product-contains',$board[0],'--pnp-instance-id',$hidInstances[$board[1]],
            '--seconds',($Seconds+5).ToString(),'--output',(Join-Path $EvidenceDirectory ($board[0]+'-hid.jsonl'))) ($board[0]+'-hid')|Out-Null
    }
    $captures=@()
    foreach($lane in @(@('forward',$selected.sinkCapture),@('reverse',$selected.sourceCapture))){
        $name=$lane[0];$endpoint=$lane[1]
        $captures += Start-OwnedDotnet @($capture,'--device-id',$endpoint.id,'--mode','exclusive','--format','pcm16',
            '--implementation','direct-client','--buffer-ms',"$BufferMs",'--seconds',"$Seconds",
            '--output',(Join-Path $EvidenceDirectory ($name+'-capture.wav')),'--strict-continuity','false','--sequence-oracle','false') ($name+'-capture')
    }
    $deadline=[DateTimeOffset]::UtcNow.AddSeconds($Seconds+30)
    while(@($captures|Where-Object{!$_.HasExited}).Count){
        if([DateTimeOffset]::UtcNow -gt $deadline){throw 'Capture deadline expired.'}
        if(@($players|Where-Object{$_.HasExited}).Count){throw 'A render process ended before both captures completed.'}
        Start-Sleep -Milliseconds 100
    }
    $reports=@{}
    foreach($name in @('forward','reverse')){
        $reports[$name]=Get-Content -LiteralPath (Join-Path $EvidenceDirectory ($name+'-capture.stdout.json')) -Raw|ConvertFrom-Json
    }
    $receipt.capture_assessment=Get-WiDACDuplexCaptureAssessment $reports.forward $reports.reverse $Seconds
    foreach($lane in @(@('forward',997),@('reverse',1499))){
        $name=$lane[0]
        & dotnet $player --analyze-tone --wav (Join-Path $EvidenceDirectory ($name+'-capture.wav')) --frequency $lane[1] --window-ms 20 --skip-seconds 0 |
            Set-Content -LiteralPath (Join-Path $EvidenceDirectory ($name+'-full-window-tone.json'))
        # Adverse analyzer exit remains recorded; no trimmed replacement verdict.
        $receipt[$name+'_tone_exit']=$LASTEXITCODE
    }
    foreach($process in $owned){
        if(!$process.WaitForExit(20000)){throw 'An owned render/diagnostic process did not finish.'}
    }
    $receipt.process_exit_codes=@($owned|ForEach-Object{$_.ExitCode})
    $receipt.execution='COMPLETED'
    if(@($receipt.process_exit_codes|Where-Object{$_ -ne 0}).Count -or $receipt.capture_assessment.host_faults.Count -or $receipt.forward_tone_exit -ne 0 -or $receipt.reverse_tone_exit -ne 0){
        $receipt.execution='COMPLETED-WITH-ADVERSE-EVIDENCE'
    }
} catch {
    $failure=$_.Exception.Message;$receipt.execution='FAILED';$receipt.error=$failure
} finally {
    foreach($process in $owned){if(!$process.HasExited){Stop-Process -Id $process.Id -Force}}
    $receipt.finished_utc=[DateTimeOffset]::UtcNow.ToString('o')
    $receipt.raw_capture_receipts='Original recording/strict outcomes retained verbatim; ASRC invalidates the exact PCM code oracle.'
    $receipt.reverse_firmware_counters='Optional reverse task logs required for reverse packet/ring attribution; Reports1-8 retain forward meanings.'
    $receipt|ConvertTo-Json -Depth 16|Set-Content -LiteralPath $receiptPath -Encoding utf8
    $files=@(Get-ChildItem -LiteralPath $EvidenceDirectory -File|ForEach-Object{
        [ordered]@{name=$_.Name;bytes=$_.Length;sha256=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()}
    })
    [ordered]@{schema='widac-duplex-evidence-files-v1';files=$files}|ConvertTo-Json -Depth 8|
        Set-Content -LiteralPath (Join-Path $EvidenceDirectory 'manifest.json') -Encoding utf8
}
if($failure){throw $failure}
if($receipt.execution -ne 'COMPLETED'){exit 4}

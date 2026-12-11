$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 'TrialStartupPolicy.ps1')
. (Join-Path $PSScriptRoot 'DuplexEvaluationPolicy.ps1')
$checks=0
$parseErrors=$null;$tokens=$null
[System.Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot 'run_duplex_trial.ps1'),[ref]$tokens,[ref]$parseErrors)|Out-Null
if($parseErrors.Count){throw ($parseErrors|Out-String)}
function Check($Condition) { $script:checks++; if(!$Condition){throw "Check $script:checks failed"} }
function Reject([scriptblock]$Action) { $rejected=$false; try { & $Action | Out-Null } catch {$rejected=$true}; Check $rejected }
$ids=@{sourceRender='sr';sourceCapture='sc';sinkRender='kr';sinkCapture='kc'}
$roots=@{sr='A';sc='A';kr='B';kc='B'}; $roles=@{A='source';B='sink'}
$endpoints=@()
foreach($k in $ids.Keys){$endpoints += [pscustomobject]@{id=$ids[$k];flow=$(if($k.EndsWith('Render')){'Render'}else{'Capture'});sampleRate=48000;channels=2;name=$k}}
Check ((Assert-WiDACDuplexMapping $endpoints $roots $roles $ids).Count -eq 4)
$bad=$roots.Clone();$bad.sc='B';Reject {Assert-WiDACDuplexMapping $endpoints $bad $roles $ids}
$badRoles=@{A='sink';B='source'};Reject {Assert-WiDACDuplexMapping $endpoints $roots $badRoles $ids}
$badIds=$ids.Clone();$badIds.sourceCapture='sr';Reject {Assert-WiDACDuplexMapping $endpoints $roots $roles $badIds}
$build=[pscustomobject]@{schema='widac-audio-udp-build-receipt-v1';role='tx';source_dirty=$false;target='esp32s3';image_sha256=('a'*64);rx_profile=@{duplex_experiment=$true}}
$install=[pscustomobject]@{schema='widac-audio-udp-app-install-v1';role='tx';imageSha256=('a'*64);imageAddress='0x10000';writeScope='application-only';applicationReadbackVerificationPassed=$true;bootloaderWritten=$false;partitionTableWritten=$false;eFusesWritten=$false}
Assert-WiDACDuplexReceipt $build $install 'tx';Check $true
$build.rx_profile.duplex_experiment=$false;Reject {Assert-WiDACDuplexReceipt $build $install 'tx'}
$build.rx_profile.duplex_experiment=$true;$install.imageSha256=('b'*64);Reject {Assert-WiDACDuplexReceipt $build $install 'tx'}
function Capture($Start,$End) {
    return [pscustomobject]@{recordingDisposition='PASS';enoughFrames=$true;silentPacketCount=0;timestampErrorPacketCount=0;devicePositionDiscontinuityCount=0;devicePositionGapFrames=0;devicePositionOverlapFrames=0;bufferErrorCount=0;eventTimeoutCount=0;hostServiceDeadlineMissCount=0;discontinuityPacketCount=0;firstQpcPosition=$Start;lastQpcPosition=$End}
}
$f=Capture 100000000 410000000;$r=Capture 101000000 411000000
$a=Get-WiDACDuplexCaptureAssessment $f $r 30
Check ($a.host_faults.Count -eq 0 -and $a.capture_overlap_seconds_lower_bound -eq 30.9)
Check ($a.physical_acceptance -eq 'HOLD' -and !$a.full_duplex_qualified)
$r=Capture 500000000 810000000;$a=Get-WiDACDuplexCaptureAssessment $f $r 30
Check ($a.host_faults -contains 'insufficient_simultaneous_capture_interval')
$r=Capture 101000000 411000000;$r.timestampErrorPacketCount=1;$a=Get-WiDACDuplexCaptureAssessment $f $r 30
Check ($a.host_faults -contains 'capture_clock_overlap_inconclusive')
$r=Capture 101000000 411000000;$r.hostServiceDeadlineMissCount=1;$a=Get-WiDACDuplexCaptureAssessment $f $r 30
Check ($a.host_faults -contains 'reverse:hostServiceDeadlineMissCount')
@{schema='widac-duplex-host-policy-fixture-v1';checks=$checks;status='PASS-offline';physical_execution=$false} | ConvertTo-Json

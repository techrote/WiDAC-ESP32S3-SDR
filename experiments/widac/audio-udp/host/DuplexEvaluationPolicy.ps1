# Offline admission, accounting and evidence packaging helpers. No hardware access.
function Assert-WiDACDuplexMapping($Endpoints, $Roots, $Roles, $Ids) {
    if (@($Ids.Values | Select-Object -Unique).Count -ne 4) { throw 'Select four distinct endpoints.' }
    $selected = @{}
    foreach ($key in @('sourceRender','sinkCapture','sinkRender','sourceCapture')) {
        $flow = if ($key.EndsWith('Render')) { 'Render' } else { 'Capture' }
        $found = @($Endpoints | Where-Object { $_.id -eq $Ids[$key] -and $_.flow -eq $flow -and $_.sampleRate -eq 48000 -and $_.channels -eq 2 })
        if ($found.Count -ne 1 -or !$Roots[$Ids[$key]]) { throw "Missing or ambiguous PCM stereo endpoint: $key" }
        $selected[$key] = $found[0]
    }
    $source = $Roots[$Ids.sourceRender]; $sink = $Roots[$Ids.sinkRender]
    if ($source -eq $sink -or $Roots[$Ids.sourceCapture] -ne $source -or $Roots[$Ids.sinkCapture] -ne $sink) {
        throw 'Render/capture pairs must resolve to two distinct physical USB composites.'
    }
    if ($Roles[$source] -ne 'source' -or $Roles[$sink] -ne 'sink') { throw 'Physical HID roles do not match the endpoint pairs.' }
    return $selected
}
function Assert-WiDACDuplexReceipt($Build, $Install, [string]$Role) {
    if ($Build.schema -ne 'widac-audio-udp-build-receipt-v1' -or $Build.role -ne $Role -or
        $Build.source_dirty -ne $false -or !$Build.rx_profile.duplex_experiment -or
        $Build.target -ne 'esp32s3' -or $Build.image_sha256 -notmatch '^[0-9a-f]{64}$') {
        throw 'A clean, role-matched duplex target build receipt is required.'
    }
    if ($Install.schema -ne 'widac-audio-udp-app-install-v1' -or $Install.role -ne $Role -or
        $Install.imageSha256 -ne $Build.image_sha256 -or $Install.imageAddress -ne '0x10000' -or
        $Install.writeScope -ne 'application-only' -or !$Install.applicationReadbackVerificationPassed) {
        throw 'The supplied local app-install receipt must identify this exact duplex image.'
    }
    if ($Install.bootloaderWritten -ne $false -or $Install.partitionTableWritten -ne $false -or $Install.eFusesWritten -ne $false) {
        throw 'The provided installation record does not preserve the requested application-only scope.'
    }
}

function Get-WiDACDuplexCaptureAssessment($Forward, $Reverse, [int]$Seconds) {
    $failures = @(); $streams = @()
    foreach ($pair in @(@('forward',$Forward),@('reverse',$Reverse))) {
        $name=$pair[0]; $r=$pair[1]; $faults=@()
        if ($null -eq $r) { $faults += 'missing_capture_receipt' }
        else {
            if ($r.recordingDisposition -ne 'PASS' -or !$r.enoughFrames) { $faults += 'incomplete_recording' }
            foreach ($counter in @('silentPacketCount','timestampErrorPacketCount','devicePositionDiscontinuityCount',
                'devicePositionGapFrames','devicePositionOverlapFrames','bufferErrorCount','eventTimeoutCount','hostServiceDeadlineMissCount')) {
                if ($null -eq $r.$counter -or [long]$r.$counter -ne 0) { $faults += $counter }
            }
            $startup=Get-WasapiStartupDiscontinuityDisposition $r
            if ($r.discontinuityPacketCount -ne 0 -and $startup.disposition -ne 'ACCEPTED-STARTUP-EVENT') { $faults += 'data_discontinuity' }
        }
        $streams += [ordered]@{direction=$name; host_faults=$faults; original_receipt_retained=$true}
        $failures += @($faults | ForEach-Object { '{0}:{1}' -f $name,$_ })
    }
    $overlap=$null; $clockStatus='INCONCLUSIVE'
    if ($null -ne $Forward -and $null -ne $Reverse -and
        $Forward.timestampErrorPacketCount -eq 0 -and $Reverse.timestampErrorPacketCount -eq 0 -and
        $null -ne $Forward.firstQpcPosition -and $null -ne $Reverse.firstQpcPosition -and
        [decimal]$Forward.lastQpcPosition -gt [decimal]$Forward.firstQpcPosition -and
        [decimal]$Reverse.lastQpcPosition -gt [decimal]$Reverse.firstQpcPosition) {
        # GetBuffer QPC values use100ns units; last is first frame of last packet.
        $start=[Math]::Max([decimal]$Forward.firstQpcPosition,[decimal]$Reverse.firstQpcPosition)
        $end=[Math]::Min([decimal]$Forward.lastQpcPosition,[decimal]$Reverse.lastQpcPosition)
        $overlap=[double](($end-$start)/10000000)
        $clockStatus=if($overlap -ge ($Seconds-1)){'SIMULTANEOUS-CAPTURE-INTERVAL-OBSERVED'}else{'INSUFFICIENT-OVERLAP'}
        if($overlap -lt ($Seconds-1)){$failures += 'insufficient_simultaneous_capture_interval'}
    } else { $failures += 'capture_clock_overlap_inconclusive' }
    return [ordered]@{
        streams=$streams; host_faults=$failures; capture_overlap_seconds_lower_bound=$overlap
        capture_overlap_status=$clockStatus; qpc_units='100ns'
        interpretation='Common-host capture interval only; no source-to-host latency or original-sample-delivery claim.'
        physical_acceptance='HOLD'; full_duplex_qualified=$false
    }
}


function Assert-WiDACDuplexFeatureCapacity([int]$FeatureReportLength) {
    # Includes report ID byte. A zero-length legacy candidate must be rejected
    # before allocating/indexing the request buffer or issuing GET_FEATURE.
    if ($FeatureReportLength -lt 57) {
        throw "Selected HID interface cannot carry the 57-byte Report 4 request (capacity $FeatureReportLength)."
    }
}

function Copy-WiDACDuplexReceiptFiles {
    param(
        [Parameter(Mandatory=$true)][string]$EvidenceDirectory,
        [Parameter(Mandatory=$true)][string]$SourceBuildReceipt,
        [Parameter(Mandatory=$true)][string]$SinkBuildReceipt,
        [Parameter(Mandatory=$true)][string]$SourceInstallReceipt,
        [Parameter(Mandatory=$true)][string]$SinkInstallReceipt
    )
    $files=[ordered]@{
        'source-build-receipt.json'=$SourceBuildReceipt
        'sink-build-receipt.json'=$SinkBuildReceipt
        'source-install-receipt.json'=$SourceInstallReceipt
        'sink-install-receipt.json'=$SinkInstallReceipt
    }
    foreach($name in $files.Keys) {
        $destination=Join-Path $EvidenceDirectory $name
        if(Test-Path -LiteralPath $destination){throw "Preserve existing evidence file: $name"}
        Copy-Item -LiteralPath $files[$name] -Destination $destination -ErrorAction Stop
        [ordered]@{
            name=$name
            bytes=(Get-Item -LiteralPath $destination).Length
            sha256=(Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash.ToLowerInvariant()
        }
    }
}

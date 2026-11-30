function Get-WasapiStartupDiscontinuityDisposition {
    param(
        [Parameter(Mandatory = $false)]$CaptureReport,
        [int]$AllowanceMilliseconds = 100
    )

    if ($null -eq $CaptureReport -or $CaptureReport.discontinuityPacketCount -le 0) {
        return [ordered]@{ disposition = 'NOT-OBSERVED'; allowanceMilliseconds = $AllowanceMilliseconds; event = $null }
    }

    $events = @($CaptureReport.dataDiscontinuityEvents)
    $event = if ($events.Count -eq 1) { $events[0] } else { $null }
    $otherReasons = @($CaptureReport.strictOutcomeReasons | Where-Object {
        $_ -ne 'wasapi_data_discontinuity' -and $_ -ne 'sequence_oracle_not_enabled'
    })
    $firstPacketOnly = $CaptureReport.discontinuityPacketCount -eq 1 -and
        $null -ne $event -and $event.packetNumber -eq 1 -and
        $event.flags -eq 'DataDiscontinuity' -and
        $event.elapsedMicroseconds -ge 0 -and
        $event.elapsedMicroseconds -le ($AllowanceMilliseconds * 1000)
    $otherwiseClean = $CaptureReport.recordingDisposition -eq 'PASS' -and
        $CaptureReport.enoughFrames -and $CaptureReport.error -eq $null -and
        $CaptureReport.silentPacketCount -eq 0 -and $CaptureReport.timestampErrorPacketCount -eq 0 -and
        $CaptureReport.devicePositionDiscontinuityCount -eq 0 -and
        $CaptureReport.devicePositionGapFrames -eq 0 -and $CaptureReport.devicePositionOverlapFrames -eq 0 -and
        $CaptureReport.bufferErrorCount -eq 0 -and $CaptureReport.eventTimeoutCount -eq 0 -and
        $CaptureReport.hostServiceDeadlineMissCount -eq 0 -and $otherReasons.Count -eq 0

    [ordered]@{
        disposition = if ($firstPacketOnly -and $otherwiseClean) { 'ACCEPTED-STARTUP-EVENT' } else { 'FAIL' }
        allowanceMilliseconds = $AllowanceMilliseconds
        event = $event
        firstPacketOnly = [bool]$firstPacketOnly
        otherwiseClean = [bool]$otherwiseClean
    }
}

function Get-FirmwareStartupUnderflowDisposition {
    param(
        [UInt64]$FullWindowFrames,
        [UInt64]$SteadyStateFrames,
        [UInt64]$AllowanceFrames = 480
    )

    if ($FullWindowFrames -eq 0 -and $SteadyStateFrames -eq 0) {
        return [ordered]@{ disposition = 'NOT-OBSERVED'; fullWindowFrames = 0; steadyStateFrames = 0; allowanceFrames = $AllowanceFrames }
    }

    $startupOnly = $SteadyStateFrames -eq 0 -and $FullWindowFrames -le $AllowanceFrames
    [ordered]@{
        disposition = if ($startupOnly) { 'ACCEPTED-STARTUP-EVENT' } else { 'FAIL' }
        fullWindowFrames = $FullWindowFrames
        steadyStateFrames = $SteadyStateFrames
        allowanceFrames = $AllowanceFrames
    }
}

function Get-WrapSafeUInt32Delta {
    param(
        [Parameter(Mandatory = $true)][UInt64]$StartValue,
        [Parameter(Mandatory = $true)][UInt64]$EndValue
    )

    $modulus = [UInt64]4294967296
    if ($EndValue -ge $StartValue) { return [UInt64]($EndValue - $StartValue) }
    [UInt64]($modulus - $StartValue + $EndValue)
}

function Get-AudioStartupDiagnosticsWindow {
    param(
        [Parameter(Mandatory = $true)][string]$LogPath,
        [Parameter(Mandatory = $true)][DateTimeOffset]$StartUtc,
        [Parameter(Mandatory = $true)][DateTimeOffset]$EndUtc,
        [int]$MaximumBoundaryAgeMilliseconds = 750,
        [int]$MaximumSampleGapMilliseconds = 1000
    )

    if (!(Test-Path -LiteralPath $LogPath -PathType Leaf) -or $EndUtc -le $StartUtc) {
        return [ordered]@{ outcome = 'INCONCLUSIVE'; reasons = @('missing_log_or_invalid_window') }
    }

    $rows = @()
    foreach ($line in Get-Content -LiteralPath $LogPath) {
        try { $row = $line | ConvertFrom-Json -ErrorAction Stop } catch { continue }
        if ($row.eventType -eq 'audio_startup_diagnostics_state' -and $row.role -eq 'sink') {
            try {
                $rows += [pscustomobject]@{
                    ObservedUtc = ([DateTimeOffset]$row.observedUtc).ToUniversalTime()
                    ElapsedSeconds = [double]$row.elapsedSeconds
                    UptimeMs = [UInt32]$row.uptimeMs
                    PrefillWaitFrames = [UInt32]$row.prefillWaitFrames
                    PrefillWaitEvents = [UInt32]$row.prefillWaitEvents
                    HardUnderflowFrames = [UInt32]$row.hardUnderflowFrames
                    HardUnderflowEvents = [UInt32]$row.hardUnderflowEvents
                    TargetFrames = [UInt16]$row.targetFrames
                    CallbackFrames = [UInt16]$row.callbackFrames
                }
            } catch { }
        }
    }

    $rows = @($rows | Sort-Object ObservedUtc)
    if ($rows.Count -lt 2) {
        return [ordered]@{
            outcome = 'INCONCLUSIVE'
            reasons = @('fewer_than_two_valid_audio_startup_reports')
            reportCount = $rows.Count
        }
    }

    $startCandidates = @($rows | Where-Object { $_.ObservedUtc -le $StartUtc })
    $endCandidates = @($rows | Where-Object { $_.ObservedUtc -ge $EndUtc })
    if ($startCandidates.Count -eq 0 -or $endCandidates.Count -eq 0) {
        return [ordered]@{
            outcome = 'INCONCLUSIVE'
            reasons = @('missing_start_or_end_boundary_sample')
            reportCount = $rows.Count
        }
    }
    $start = $startCandidates[-1]
    $end = $endCandidates[0]
    $startAgeMs = [double]($StartUtc - $start.ObservedUtc).TotalMilliseconds
    $endAgeMs = [double]($end.ObservedUtc - $EndUtc).TotalMilliseconds
    $windowRows = @($rows | Where-Object {
        $_.ObservedUtc -ge $start.ObservedUtc -and $_.ObservedUtc -le $end.ObservedUtc
    })
    $maxGapMs = 0.0
    for ($i = 1; $i -lt $windowRows.Count; $i++) {
        $gap = [double]($windowRows[$i].ObservedUtc - $windowRows[$i - 1].ObservedUtc).TotalMilliseconds
        if ($gap -gt $maxGapMs) { $maxGapMs = $gap }
    }
    $prefillFrames = Get-WrapSafeUInt32Delta $start.PrefillWaitFrames $end.PrefillWaitFrames
    $prefillEvents = Get-WrapSafeUInt32Delta $start.PrefillWaitEvents $end.PrefillWaitEvents
    $hardFrames = Get-WrapSafeUInt32Delta $start.HardUnderflowFrames $end.HardUnderflowFrames
    $hardEvents = Get-WrapSafeUInt32Delta $start.HardUnderflowEvents $end.HardUnderflowEvents
    $targetMatches = $start.TargetFrames -eq 960 -and $end.TargetFrames -eq 960 -and
        $start.TargetFrames -eq $end.TargetFrames -and $start.CallbackFrames -eq 480 -and
        $end.CallbackFrames -eq 480
    $reasons = @()
    if ($startAgeMs -gt $MaximumBoundaryAgeMilliseconds) { $reasons += 'start_boundary_too_old' }
    if ($endAgeMs -gt $MaximumBoundaryAgeMilliseconds) { $reasons += 'end_boundary_too_old' }
    if ($maxGapMs -gt $MaximumSampleGapMilliseconds) { $reasons += 'audio_startup_report_gap' }
    if (!$targetMatches) { $reasons += 'unexpected_profile_target_or_callback_size' }

    [ordered]@{
        outcome = if ($reasons.Count -eq 0) { 'PASS' } else { 'INCONCLUSIVE' }
        reasons = $reasons
        requestedStartUtc = $StartUtc.ToUniversalTime().ToString('o')
        requestedEndUtc = $EndUtc.ToUniversalTime().ToString('o')
        sampledStartUtc = $start.ObservedUtc.ToString('o')
        sampledEndUtc = $end.ObservedUtc.ToString('o')
        startBoundaryAgeMilliseconds = $startAgeMs
        endBoundaryAgeMilliseconds = $endAgeMs
        maximumSampleGapMilliseconds = $maxGapMs
        maximumBoundaryAgeMilliseconds = $MaximumBoundaryAgeMilliseconds
        maximumAllowedSampleGapMilliseconds = $MaximumSampleGapMilliseconds
        reportCount = $windowRows.Count
        targetFrames = $end.TargetFrames
        callbackFrames = $end.CallbackFrames
        prefillWaitFrames = $prefillFrames
        prefillWaitEvents = $prefillEvents
        hardUnderflowFrames = $hardFrames
        hardUnderflowEvents = $hardEvents
        profileValidated = [bool]$targetMatches
    }
}

function Get-FirmwareStartupPrefillDisposition {
    param(
        [UInt64]$FullWindowFrames,
        [UInt64]$SteadyStateFrames,
        [UInt64]$PrefillWaitFrames,
        [UInt64]$HardUnderflowFrames,
        [UInt64]$TargetFrames = 960
    )

    if ($FullWindowFrames -eq 0 -and $SteadyStateFrames -eq 0 -and
        $PrefillWaitFrames -eq 0 -and $HardUnderflowFrames -eq 0) {
        return [ordered]@{
            disposition = 'NOT-OBSERVED'
            fullWindowFrames = 0
            steadyStateFrames = 0
            prefillWaitFrames = 0
            hardUnderflowFrames = 0
            targetFrames = $TargetFrames
        }
    }

    $countersConsistent = ($PrefillWaitFrames + $HardUnderflowFrames) -eq $FullWindowFrames
    $startupPrefillOnly = $SteadyStateFrames -eq 0 -and $HardUnderflowFrames -eq 0 -and
        $PrefillWaitFrames -le $TargetFrames -and $TargetFrames -eq 960 -and $countersConsistent
    [ordered]@{
        disposition = if ($startupPrefillOnly) { 'ACCEPTED-STARTUP-PREFILL' } else { 'FAIL' }
        fullWindowFrames = $FullWindowFrames
        steadyStateFrames = $SteadyStateFrames
        prefillWaitFrames = $PrefillWaitFrames
        hardUnderflowFrames = $HardUnderflowFrames
        targetFrames = $TargetFrames
        prefillAllowanceFrames = 960
        countersConsistent = [bool]$countersConsistent
    }
}

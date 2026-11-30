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

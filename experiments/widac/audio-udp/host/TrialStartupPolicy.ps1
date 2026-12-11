function Wait-ForHidFeatureEvent {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$EventType,
        [Parameter(Mandatory = $true)][System.Diagnostics.Process]$Process,
        [int]$TimeoutMilliseconds = 5000
    )

    $deadline = [DateTime]::UtcNow.AddMilliseconds($TimeoutMilliseconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        if (Test-Path -LiteralPath $Path -PathType Leaf) {
            $stream = $null
            $reader = $null
            try {
                # The Feature probe keeps its JSONL writer open with FileShare.Read.
                # Open the polling reader with ReadWrite sharing so Windows permits
                # the writer's active write handle while each flushed row is read.
                $stream = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open,
                    [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
                $reader = [System.IO.StreamReader]::new($stream)
                while ($null -ne ($line = $reader.ReadLine())) {
                    try { $row = $line | ConvertFrom-Json -ErrorAction Stop } catch { continue }
                    if ($row.eventType -eq $EventType -and $row.role -eq 'sink' -and
                        $row.reportVersion -eq 4 -and $row.observedUtc) {
                        return $row
                    }
                }
            } catch { }
            finally {
                if ($null -ne $reader) { $reader.Dispose() }
                elseif ($null -ne $stream) { $stream.Dispose() }
            }
        }
        if ($Process.HasExited) { return $null }
        Start-Sleep -Milliseconds 25
    }
    return $null
}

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
        [int]$MaximumSampleGapMilliseconds = 1000,
        [ValidateSet(960, 1200, 1440)][int]$ExpectedTargetFrames = 960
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
                    ReportVersion = [byte]$row.reportVersion
                    UptimeMs = [UInt32]$row.uptimeMs
                    PrefillWaitFrames = [UInt32]$row.prefillWaitFrames
                    PrefillWaitEvents = [UInt32]$row.prefillWaitEvents
                    LastPrefillUptimeMs = [UInt32]$row.lastPrefillUptimeMs
                    HardUnderflowFrames = [UInt32]$row.hardUnderflowFrames
                    HardUnderflowEvents = [UInt32]$row.hardUnderflowEvents
                    SessionResetSilenceFrames = [UInt32]$row.sessionResetSilenceFrames
                    SessionResetSilenceEvents = [UInt32]$row.sessionResetSilenceEvents
                    LastSessionResetSilenceUptimeMs = [UInt32]$row.lastSessionResetSilenceUptimeMs
                    TargetFrames = [UInt16]$row.targetFrames
                    CallbackFrames = [UInt16]$row.callbackFrames
                    StreamActive = [bool]$row.streamActive
                    AsrcPrimed = [bool]$row.asrcPrimed
                    StreamStartAvailableFrames = if ($null -ne $row.streamStartAvailableFrames) {
                        [UInt16]$row.streamStartAvailableFrames
                    } else { $null }
                    StreamStartCorrectionPpm = if ($null -ne $row.streamStartCorrectionPpm) {
                        [Int16]$row.streamStartCorrectionPpm
                    } else { $null }
                    StreamStartGeneration = if ($null -ne $row.streamStartGeneration) {
                        [UInt16]$row.streamStartGeneration
                    } else { $null }
                    StreamPrefillTrimmedFrames = if ($null -ne $row.streamPrefillTrimmedFrames) {
                        [UInt32]$row.streamPrefillTrimmedFrames
                    } else { [UInt32]0 }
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
    $resetSilenceFrames = Get-WrapSafeUInt32Delta $start.SessionResetSilenceFrames $end.SessionResetSilenceFrames
    $resetSilenceEvents = Get-WrapSafeUInt32Delta $start.SessionResetSilenceEvents $end.SessionResetSilenceEvents
    $targetMatches = @($windowRows | Where-Object {
        $_.TargetFrames -ne $ExpectedTargetFrames -or $_.CallbackFrames -ne 480
    }).Count -eq 0
    $versionMatches = $start.ReportVersion -in @(2, 3, 4) -and @($windowRows | Where-Object {
        $_.ReportVersion -ne $start.ReportVersion
    }).Count -eq 0

    $streamStartTelemetry = [ordered]@{
        outcome = 'NOT-SUPPORTED'
        reasons = @()
        firstObservedActivePrimedUtc = $null
        firstReadAvailableFrames = $null
        firstReadCorrectionPpm = $null
        targetFrames = $null
        trimmedFramesDelta = $null
        trimmedFramesCumulative = $null
        baselineStreamStartGeneration = $null
        streamStartGeneration = $null
        generationAdvance = $null
        generationValidated = $false
    }
    $unexpectedGeneration = $false
    $missingGenerationAfterCommit = $false
    $unadvancedGenerationSamples = @()
    $ambiguousGenerationSamples = @()
    if ($start.ReportVersion -in @(3, 4) -and $end.ReportVersion -eq $start.ReportVersion) {
        $trimmedFramesDelta = Get-WrapSafeUInt32Delta `
            $start.StreamPrefillTrimmedFrames $end.StreamPrefillTrimmedFrames
        $firstReadSamples = @($rows | Where-Object {
            $_.ObservedUtc -ge $StartUtc.ToUniversalTime() -and
            $_.ObservedUtc -le $end.ObservedUtc -and
            $_.ReportVersion -eq $start.ReportVersion -and $_.StreamActive -and $_.AsrcPrimed
        } | Sort-Object ObservedUtc)
        $firstReadSample = $null
        if ($start.ReportVersion -eq 3) {
            if ($firstReadSamples.Count -gt 0) { $firstReadSample = $firstReadSamples[0] }
        } else {
            $baselineGeneration = $start.StreamStartGeneration
            if ($null -ne $baselineGeneration) {
                $streamStartTelemetry.baselineStreamStartGeneration = $baselineGeneration
                $advancedGenerationSamples = @($firstReadSamples | Where-Object {
                    if ($null -eq $_.StreamStartGeneration) { return $false }
                    $advance = ([int]$_.StreamStartGeneration - [int]$baselineGeneration + 16384) % 16384
                    return $advance -gt 0 -and $advance -lt 8192
                })
                $unadvancedGenerationSamples = @($firstReadSamples | Where-Object {
                    $null -ne $_.StreamStartGeneration -and
                    $_.StreamStartGeneration -eq $baselineGeneration
                })
                $ambiguousGenerationSamples = @($firstReadSamples | Where-Object {
                    if ($null -eq $_.StreamStartGeneration) { return $false }
                    $advance = ([int]$_.StreamStartGeneration - [int]$baselineGeneration + 16384) % 16384
                    return $advance -ge 8192
                })
                if ($advancedGenerationSamples.Count -gt 0) {
                    $firstReadSample = $advancedGenerationSamples[0]
                    $generationAdvance = ([int]$firstReadSample.StreamStartGeneration -
                        [int]$baselineGeneration + 16384) % 16384
                    $streamStartTelemetry.generationAdvance = $generationAdvance
                }
            }
            $streamStartTelemetry.generationValidated = $null -ne $firstReadSample
            if ($null -ne $firstReadSample) {
                $streamStartTelemetry.streamStartGeneration = $firstReadSample.StreamStartGeneration
                $postCommitSamples = @($firstReadSamples | Where-Object {
                    $_.ObservedUtc -ge $firstReadSample.ObservedUtc
                })
                $unexpectedGeneration = @($postCommitSamples | Where-Object {
                    $null -ne $_.StreamStartGeneration -and
                    $_.StreamStartGeneration -ne $firstReadSample.StreamStartGeneration
                }).Count -gt 0
                $missingGenerationAfterCommit = @($postCommitSamples | Where-Object {
                    $null -eq $_.StreamStartGeneration
                }).Count -gt 0
            } else {
                $unexpectedGeneration = $false
                $missingGenerationAfterCommit = $false
            }
        }
        $streamStartTelemetry.outcome = if ($null -eq $firstReadSample) {
            if ($start.ReportVersion -eq 4 -and $ambiguousGenerationSamples.Count -gt 0) { 'FAIL' }
            elseif ($start.ReportVersion -eq 4 -and $unadvancedGenerationSamples.Count -gt 0) { 'FAIL' }
            else { 'INCONCLUSIVE' }
        } elseif ($start.ReportVersion -eq 4 -and $unexpectedGeneration) {
            'FAIL'
        } elseif ($start.ReportVersion -eq 4 -and $missingGenerationAfterCommit) {
            'INCONCLUSIVE'
        } elseif ($firstReadSample.TargetFrames -ne $ExpectedTargetFrames -or $firstReadSample.CallbackFrames -ne 480) {
            'FAIL'
        } elseif ($null -eq $firstReadSample.StreamStartAvailableFrames) {
            'INCONCLUSIVE'
        } elseif ($firstReadSample.StreamStartAvailableFrames -lt $ExpectedTargetFrames) {
            'FAIL'
        } else {
            'PASS'
        }
        $streamStartTelemetry.reasons = if ($null -eq $firstReadSample) {
            if ($start.ReportVersion -eq 4 -and $ambiguousGenerationSamples.Count -gt 0) {
                @('stream_start_generation_advance_ambiguous')
            } elseif ($start.ReportVersion -eq 4 -and $unadvancedGenerationSamples.Count -gt 0) {
                @('stream_start_generation_not_advanced')
            } elseif ($start.ReportVersion -eq 4) {
                @('active_primed_v4_start_generation_or_baseline_not_observed')
            } else {
                @('active_primed_v3_first_read_not_observed')
            }
        } elseif ($start.ReportVersion -eq 4 -and $unexpectedGeneration) {
            @('stream_start_generation_changed_during_capture')
        } elseif ($start.ReportVersion -eq 4 -and $missingGenerationAfterCommit) {
            @('stream_start_generation_telemetry_missing_after_start')
        } elseif ($firstReadSample.TargetFrames -ne $ExpectedTargetFrames -or $firstReadSample.CallbackFrames -ne 480) {
            @('first_read_profile_target_or_callback_mismatch')
        } elseif ($null -eq $firstReadSample.StreamStartAvailableFrames) {
            @('first_read_available_frames_missing')
        } elseif ($firstReadSample.StreamStartAvailableFrames -lt $ExpectedTargetFrames) {
            @('first_read_available_frames_below_target')
        } else { @() }
        $streamStartTelemetry.firstObservedActivePrimedUtc = if ($null -ne $firstReadSample) {
            $firstReadSample.ObservedUtc.ToString('o')
        } else { $null }
        $streamStartTelemetry.firstReadAvailableFrames = if ($null -ne $firstReadSample) {
            $firstReadSample.StreamStartAvailableFrames
        } else { $null }
        $streamStartTelemetry.firstReadCorrectionPpm = if ($null -ne $firstReadSample) {
            $firstReadSample.StreamStartCorrectionPpm
        } else { $null }
        $streamStartTelemetry.targetFrames = if ($null -ne $firstReadSample) {
            $firstReadSample.TargetFrames
        } else { $end.TargetFrames }
        $streamStartTelemetry.trimmedFramesDelta = $trimmedFramesDelta
        $streamStartTelemetry.trimmedFramesCumulative = $end.StreamPrefillTrimmedFrames
    }

    $prefillEventSample = $null
    $resetEventSample = $null
    $previous = $start
    foreach ($row in $windowRows) {
        if ($row.ObservedUtc -le $start.ObservedUtc) { continue }
        $newPrefillEvents = Get-WrapSafeUInt32Delta $previous.PrefillWaitEvents $row.PrefillWaitEvents
        if ($newPrefillEvents -gt 0) {
            $prefillEventSample = $row
        }
        $newResetEvents = Get-WrapSafeUInt32Delta $previous.SessionResetSilenceEvents $row.SessionResetSilenceEvents
        if ($newResetEvents -gt 0) {
            $resetEventSample = $row
        }
        $previous = $row
    }
    $prefillWaitOffsetMs = $null
    if ($prefillEvents -eq 1 -and $null -ne $prefillEventSample) {
        $modulus = [UInt64]4294967296
        $elapsedBeforeStartMs = [UInt64][math]::Max(0, [math]::Round(
            ($StartUtc - $start.ObservedUtc).TotalMilliseconds))
        $estimatedStartUptime = ([UInt64]$start.UptimeMs + $elapsedBeforeStartMs) % $modulus
        $forwardOffset = Get-WrapSafeUInt32Delta $estimatedStartUptime `
            $prefillEventSample.LastPrefillUptimeMs
        if ($forwardOffset -le [UInt64]2147483647) {
            $prefillWaitOffsetMs = [double]$forwardOffset
        } else {
            $prefillWaitOffsetMs = -[double]($modulus - $forwardOffset)
        }
    }
    $resetSilenceOffsetMs = $null
    $resetSilenceAtStart = $false
    if ($resetSilenceEvents -eq 1 -and $null -ne $resetEventSample) {
        $modulus = [UInt64]4294967296
        $elapsedBeforeStartMs = [UInt64][math]::Max(0, [math]::Round(
            ($StartUtc - $start.ObservedUtc).TotalMilliseconds))
        $estimatedStartUptime = ([UInt64]$start.UptimeMs + $elapsedBeforeStartMs) % $modulus
        $forwardOffset = Get-WrapSafeUInt32Delta $estimatedStartUptime `
            $resetEventSample.LastSessionResetSilenceUptimeMs
        if ($forwardOffset -le [UInt64]2147483647) {
            $resetSilenceOffsetMs = [double]$forwardOffset
        } else {
            $resetSilenceOffsetMs = -[double]($modulus - $forwardOffset)
        }
        # The USB stream and feature report clocks are observed independently;
        # permit 100 ms early measurement skew, but only 250 ms after start.
        $resetSilenceAtStart = $resetSilenceFrames -eq 480 -and
            $resetSilenceOffsetMs -ge -100 -and $resetSilenceOffsetMs -le 250
    }
    $reasons = @()
    if ($startAgeMs -gt $MaximumBoundaryAgeMilliseconds) { $reasons += 'start_boundary_too_old' }
    if ($endAgeMs -gt $MaximumBoundaryAgeMilliseconds) { $reasons += 'end_boundary_too_old' }
    if ($maxGapMs -gt $MaximumSampleGapMilliseconds) { $reasons += 'audio_startup_report_gap' }
    if (!$targetMatches) { $reasons += 'unexpected_profile_target_or_callback_size' }
    if (!$versionMatches) { $reasons += 'unsupported_audio_startup_report_version' }
    if ($streamStartTelemetry.outcome -eq 'FAIL') {
        if ($streamStartTelemetry.reasons -contains 'first_read_available_frames_below_target') {
            $reasons += 'stream_start_available_frames_below_target'
        } else {
            $reasons += @($streamStartTelemetry.reasons)
        }
    } elseif ($streamStartTelemetry.outcome -eq 'INCONCLUSIVE') {
        $reasons += 'stream_start_first_read_telemetry_inconclusive'
    }
    if ($resetSilenceEvents -gt 0 -and !$resetSilenceAtStart) {
        $reasons += 'session_reset_silence_not_confined_to_startup'
    }

    [ordered]@{
        outcome = if ($streamStartTelemetry.outcome -eq 'FAIL') { 'FAIL' } elseif ($reasons.Count -eq 0) { 'PASS' } else { 'INCONCLUSIVE' }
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
        reportVersion = $end.ReportVersion
        targetFrames = $end.TargetFrames
        expectedTargetFrames = $ExpectedTargetFrames
        callbackFrames = $end.CallbackFrames
        prefillWaitFrames = $prefillFrames
        prefillWaitEvents = $prefillEvents
        prefillWaitOffsetFromStartMilliseconds = $prefillWaitOffsetMs
        hardUnderflowFrames = $hardFrames
        hardUnderflowEvents = $hardEvents
        sessionResetSilenceFrames = $resetSilenceFrames
        sessionResetSilenceEvents = $resetSilenceEvents
        sessionResetSilenceOffsetFromStartMilliseconds = $resetSilenceOffsetMs
        sessionResetSilenceAtStart = [bool]$resetSilenceAtStart
        profileValidated = [bool]$targetMatches
        reportVersionValidated = [bool]$versionMatches
        streamStartTelemetry = $streamStartTelemetry
    }
}

function Get-FirmwareStartupPrefillDisposition {
    param(
        [UInt64]$FullWindowFrames,
        [UInt64]$SteadyStateFrames,
        [UInt64]$PrefillWaitFrames,
        [UInt64]$HardUnderflowFrames,
        [UInt64]$TargetFrames = 960,
        [UInt64]$SessionResetSilenceFrames = 0,
        [UInt64]$SessionResetSilenceEvents = 0,
        [UInt64]$PrefillWaitEvents = 0,
        [bool]$SessionResetSilenceAtStart = $false,
        [UInt64]$CallbackFrames = 480,
        [double]$PrefillWaitOffsetFromStartMilliseconds = [double]::NaN,
        [double]$SessionResetSilenceOffsetFromStartMilliseconds = [double]::NaN,
        [double]$CounterWindowStartAgeMilliseconds = [double]::NaN,
        [double]$CounterWindowEndAgeMilliseconds = [double]::NaN,
        [double]$CaptureDurationMilliseconds = [double]::NaN,
        [ValidateRange(0, 1000)][double]$CounterBoundaryGuardMilliseconds = 20,
        [ValidateSet(960, 1200, 1440)][int]$ExpectedTargetFrames = 960
    )

    if ($FullWindowFrames -eq 0 -and $SteadyStateFrames -eq 0 -and
        $PrefillWaitFrames -eq 0 -and $HardUnderflowFrames -eq 0 -and
        $SessionResetSilenceFrames -eq 0 -and $SessionResetSilenceEvents -eq 0) {
        return [ordered]@{
            disposition = 'NOT-OBSERVED'
            fullWindowFrames = 0
            steadyStateFrames = 0
            prefillWaitFrames = 0
            hardUnderflowFrames = 0
            sessionResetSilenceFrames = 0
            sessionResetSilenceEvents = 0
            targetFrames = $TargetFrames
        }
    }

    $expectedCounterFrames = $PrefillWaitFrames + $HardUnderflowFrames +
        $SessionResetSilenceFrames
    $counterBoundaryAmbiguous = $false
    $prefillIncludedInCounterWindow = $PrefillWaitFrames -gt 0
    $resetSilenceIncludedInCounterWindow = $SessionResetSilenceFrames -gt 0
    $counterBoundsAvailable = ![double]::IsNaN($CounterWindowStartAgeMilliseconds) -and
        ![double]::IsNaN($CounterWindowEndAgeMilliseconds) -and
        ![double]::IsNaN($CaptureDurationMilliseconds)
    if ($counterBoundsAvailable) {
        $counterStartOffsetMs = -$CounterWindowStartAgeMilliseconds
        $counterEndOffsetMs = $CaptureDurationMilliseconds + $CounterWindowEndAgeMilliseconds
        # Provisional guard only: report-6 and report-3 host timestamps bracket different sides
        # of blocking HID operations. No hard absolute skew bound is currently calibrated.
        $boundaryMarginMs = $CounterBoundaryGuardMilliseconds
        $prefillIncludedInCounterWindow = $false
        $resetSilenceIncludedInCounterWindow = $false

        if ($PrefillWaitFrames -gt 0) {
            if ($PrefillWaitEvents -eq 1 -and
                ![double]::IsNaN($PrefillWaitOffsetFromStartMilliseconds)) {
                $prefillOffset = $PrefillWaitOffsetFromStartMilliseconds
                if ([math]::Abs($prefillOffset - $counterStartOffsetMs) -le $boundaryMarginMs -or
                    [math]::Abs($prefillOffset - $counterEndOffsetMs) -le $boundaryMarginMs) {
                    $counterBoundaryAmbiguous = $true
                } else {
                    $prefillIncludedInCounterWindow = $prefillOffset -gt $counterStartOffsetMs -and
                        $prefillOffset -lt $counterEndOffsetMs
                }
            } elseif ($PrefillWaitEvents -gt 1 -and
                ($PrefillWaitFrames + $HardUnderflowFrames + $SessionResetSilenceFrames) -ne $FullWindowFrames) {
                $counterBoundaryAmbiguous = $true
            }
        }
        if ($SessionResetSilenceFrames -gt 0) {
            if ($SessionResetSilenceEvents -eq 1 -and
                ![double]::IsNaN($SessionResetSilenceOffsetFromStartMilliseconds)) {
                $resetOffset = $SessionResetSilenceOffsetFromStartMilliseconds
                if ([math]::Abs($resetOffset - $counterStartOffsetMs) -le $boundaryMarginMs -or
                    [math]::Abs($resetOffset - $counterEndOffsetMs) -le $boundaryMarginMs) {
                    $counterBoundaryAmbiguous = $true
                } else {
                    $resetSilenceIncludedInCounterWindow = $resetOffset -gt $counterStartOffsetMs -and
                        $resetOffset -lt $counterEndOffsetMs
                }
            } elseif ($SessionResetSilenceEvents -gt 1 -and
                ($PrefillWaitFrames + $HardUnderflowFrames + $SessionResetSilenceFrames) -ne $FullWindowFrames) {
                $counterBoundaryAmbiguous = $true
            }
        }
        $expectedCounterFrames = $HardUnderflowFrames
        if ($prefillIncludedInCounterWindow) { $expectedCounterFrames += $PrefillWaitFrames }
        if ($resetSilenceIncludedInCounterWindow) { $expectedCounterFrames += $SessionResetSilenceFrames }
    }
    $countersConsistent = $expectedCounterFrames -eq $FullWindowFrames
    ## Profile target does not increase the historical silence allowance.
    $prefillValid = $PrefillWaitFrames -le 960 -and
        (($PrefillWaitFrames -eq 0 -and $PrefillWaitEvents -eq 0) -or
         ($PrefillWaitFrames -gt 0 -and $PrefillWaitEvents -ge 1 -and $PrefillWaitEvents -le 2))
    $resetSilenceValid = ($SessionResetSilenceFrames -eq 0 -and $SessionResetSilenceEvents -eq 0) -or
        ($SessionResetSilenceFrames -eq $CallbackFrames -and $SessionResetSilenceEvents -eq 1 -and
         $SessionResetSilenceAtStart)
    $startupPrefillOnly = $SteadyStateFrames -eq 0 -and $HardUnderflowFrames -eq 0 -and
        $TargetFrames -eq $ExpectedTargetFrames -and $CallbackFrames -eq 480 -and $prefillValid -and
        $resetSilenceValid -and $countersConsistent -and
        $FullWindowFrames -le (960 + $CallbackFrames)
    $disposition = if ($counterBoundaryAmbiguous) { 'INCONCLUSIVE' }
        elseif (!$startupPrefillOnly) { 'FAIL' }
        elseif ($SessionResetSilenceFrames -gt 0 -and $PrefillWaitFrames -gt 0) { 'ACCEPTED-STARTUP-RESET-PREFILL' }
        elseif ($SessionResetSilenceFrames -gt 0) { 'ACCEPTED-STARTUP-RESET-SILENCE' }
        elseif ($PrefillWaitFrames -gt 0) { 'ACCEPTED-STARTUP-PREFILL' }
        else { 'FAIL' }
    [ordered]@{
        disposition = $disposition
        fullWindowFrames = $FullWindowFrames
        steadyStateFrames = $SteadyStateFrames
        prefillWaitFrames = $PrefillWaitFrames
        hardUnderflowFrames = $HardUnderflowFrames
        sessionResetSilenceFrames = $SessionResetSilenceFrames
        sessionResetSilenceEvents = $SessionResetSilenceEvents
        prefillWaitEvents = $PrefillWaitEvents
        targetFrames = $TargetFrames
        expectedTargetFrames = $ExpectedTargetFrames
        prefillAllowanceFrames = 960
        resetSilenceAllowanceFrames = $CallbackFrames
        expectedCounterWindowFrames = $expectedCounterFrames
        countersConsistent = [bool]$countersConsistent
        counterBoundaryAmbiguous = [bool]$counterBoundaryAmbiguous
        counterBoundaryGuardMilliseconds = if ($counterBoundsAvailable) { $CounterBoundaryGuardMilliseconds } else { $null }
        counterTimestampUncertainty = if ($counterBoundsAvailable) { 'PROVISIONAL_NOT_HARD_BOUND' } else { $null }
        counterWindowStartAgeMilliseconds = if ($counterBoundsAvailable) { $CounterWindowStartAgeMilliseconds } else { $null }
        counterWindowEndAgeMilliseconds = if ($counterBoundsAvailable) { $CounterWindowEndAgeMilliseconds } else { $null }
        prefillWaitOffsetFromStartMilliseconds = if (![double]::IsNaN($PrefillWaitOffsetFromStartMilliseconds)) { $PrefillWaitOffsetFromStartMilliseconds } else { $null }
        prefillIncludedInCounterWindow = [bool]$prefillIncludedInCounterWindow
        sessionResetSilenceOffsetFromStartMilliseconds = if (![double]::IsNaN($SessionResetSilenceOffsetFromStartMilliseconds)) { $SessionResetSilenceOffsetFromStartMilliseconds } else { $null }
        sessionResetSilenceIncludedInCounterWindow = [bool]$resetSilenceIncludedInCounterWindow
        resetSilenceAtStart = [bool]$SessionResetSilenceAtStart
    }
}

function Get-ToneStartupDisposition {
    param(
        [Parameter(Mandatory = $true)][AllowNull()][object]$ToneAnalysis,
        [object]$SteadyToneAnalysis = $null,
        [int]$AllowInitialSilenceFrames = 0
    )
    if ($null -eq $ToneAnalysis -or $ToneAnalysis.firstCaptureFrames -ne 960 -or
        $ToneAnalysis.startupCaptureProbeFrames -ne 1440 -or
        $ToneAnalysis.startupCaptureFrames -ne 1440 -or
        $null -eq $ToneAnalysis.firstCaptureWindowRms -or
        $null -eq $ToneAnalysis.firstCaptureRequestedToneRms -or
        $null -eq $ToneAnalysis.medianToneWindowRms -or
        $ToneAnalysis.firstCapturedWindowFrames -ne 480 -or
        $ToneAnalysis.secondCapturedWindowFrames -ne 480 -or
        $ToneAnalysis.thirdCapturedWindowFrames -ne 480 -or
        $null -eq $ToneAnalysis.firstCapturedWindowRms -or
        $null -eq $ToneAnalysis.firstCapturedWindowMaximumAbsoluteSample -or
        $null -eq $ToneAnalysis.firstCapturedWindowRequestedToneRms -or
        $null -eq $ToneAnalysis.secondCapturedWindowRms -or
        $null -eq $ToneAnalysis.secondCapturedWindowMaximumAbsoluteSample -or
        $null -eq $ToneAnalysis.secondCapturedWindowRequestedToneRms -or
        $null -eq $ToneAnalysis.thirdCapturedWindowRms -or
        $null -eq $ToneAnalysis.thirdCapturedWindowRequestedToneRms -or
        $null -eq $ToneAnalysis.thirdCapturedWindowMaximumAbsoluteSample) {
        return [ordered]@{ disposition = 'INCONCLUSIVE'; reason = 'first_capture_tone_measurement_missing' }
    }
    if ($ToneAnalysis.outcome -eq 'PASS' -and $ToneAnalysis.firstCaptureWindowRms -ge 50 -and
        $ToneAnalysis.firstCaptureRequestedToneRms -ge ($ToneAnalysis.medianToneWindowRms * 0.92)) {
        return [ordered]@{
            disposition = 'PASS-FIRST-WINDOW-CURRENT-TONE'
            firstCaptureFrames = 960
            firstCaptureWindowRms = $ToneAnalysis.firstCaptureWindowRms
            firstCaptureRequestedToneRms = $ToneAnalysis.firstCaptureRequestedToneRms
            medianToneWindowRms = $ToneAnalysis.medianToneWindowRms
        }
    }

    $firstTenMsCaptureIsSilent = $ToneAnalysis.firstCapturedWindowFrames -eq 480 -and
        $ToneAnalysis.firstCapturedWindowMaximumAbsoluteSample -eq 0
    $secondTenMsCaptureIsSilent = $ToneAnalysis.secondCapturedWindowFrames -eq 480 -and
        $ToneAnalysis.secondCapturedWindowMaximumAbsoluteSample -eq 0
    $secondTenMsCaptureIsCurrentTone = $ToneAnalysis.secondCapturedWindowFrames -eq 480 -and
        $ToneAnalysis.secondCapturedWindowRms -ge 50 -and
        $ToneAnalysis.secondCapturedWindowRequestedToneRms -ge ($ToneAnalysis.medianToneWindowRms * 0.92)
    $onlyFirstTwentyMsAttenuated = $ToneAnalysis.attenuatedWindows -eq 1 -and
        @($ToneAnalysis.attenuatedWindowRuns).Count -eq 1 -and
        $ToneAnalysis.attenuatedWindowRuns[0].startFrame -eq 0 -and
        $ToneAnalysis.attenuatedWindowRuns[0].endFrameExclusive -eq 960 -and
        $ToneAnalysis.attenuatedWindowRuns[0].windowCount -eq 1
    $singleInitialSilentCaptureSlice = $firstTenMsCaptureIsSilent -and $secondTenMsCaptureIsCurrentTone -and
        $onlyFirstTwentyMsAttenuated
    if ($AllowInitialSilenceFrames -eq 480 -and $singleInitialSilentCaptureSlice -and
        $null -ne $SteadyToneAnalysis -and $SteadyToneAnalysis.outcome -eq 'PASS') {
        return [ordered]@{
            disposition = 'PASS-WITH-FIRST-10MS-CAPTURE-SILENCE-EXCEPTION'
            firstCapturedWindowFrames = 480
            firstCapturedWindowRms = $ToneAnalysis.firstCapturedWindowRms
            firstCapturedWindowMaximumAbsoluteSample = $ToneAnalysis.firstCapturedWindowMaximumAbsoluteSample
            secondCapturedWindowRms = $ToneAnalysis.secondCapturedWindowRms
            secondCapturedWindowRequestedToneRms = $ToneAnalysis.secondCapturedWindowRequestedToneRms
            steadyAnalysisOutcome = $SteadyToneAnalysis.outcome
        }
    }
    [ordered]@{
        disposition = 'FAIL'
        reason = if ($firstTenMsCaptureIsSilent -and $secondTenMsCaptureIsSilent) {
            'two_initial_10ms_capture_slices_are_silent_and_exceed_the_declared_single_slice_exception'
        } elseif ($firstTenMsCaptureIsSilent) {
            'initial_silence_exceeds_the_single_10ms_capture_slice_exception_or_steady_audio_failed'
        } else {
            'first_capture_interval_not_the_current_tone'
        }
        firstCaptureFrames = 960
        firstCaptureWindowRms = $ToneAnalysis.firstCaptureWindowRms
        firstCaptureRequestedToneRms = $ToneAnalysis.firstCaptureRequestedToneRms
        medianToneWindowRms = $ToneAnalysis.medianToneWindowRms
    }
}

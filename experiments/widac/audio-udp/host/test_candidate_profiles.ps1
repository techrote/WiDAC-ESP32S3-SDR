# Offline only. No endpoint discovery, hardware access or profile installation.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'TrialStartupPolicy.ps1')
$path = [IO.Path]::GetTempFileName()
$checks = 0
try {
    $start = [DateTimeOffset]'2026-12-11T00:00:01Z'
    $end = [DateTimeOffset]'2026-12-11T00:00:01.5Z'
    foreach ($target in @(960,1200,1440)) {
        $rows = @()
        foreach ($i in @(0,1,2)) {
            $rows += [ordered]@{
                eventType='audio_startup_diagnostics_state'; role='sink'; reportVersion=4
                observedUtc=([DateTimeOffset]'2026-12-11T00:00:00.9Z').AddMilliseconds(@(0,300,700)[$i]).ToString('o')
                elapsedSeconds=@(0.9,1.2,1.6)[$i]; uptimeMs=@(900,1200,1600)[$i]
                prefillWaitFrames=0; prefillWaitEvents=0; hardUnderflowFrames=0; hardUnderflowEvents=0
                sessionResetSilenceFrames=0; sessionResetSilenceEvents=0; lastSessionResetSilenceUptimeMs=0
                targetFrames=$target; callbackFrames=480; streamActive=($i -gt 0); asrcPrimed=($i -gt 0)
                streamStartAvailableFrames=$target; streamStartCorrectionPpm=0; streamPrefillTrimmedFrames=0
                streamStartGeneration=@(5,6,6)[$i]
            }
        }
        @($rows | ForEach-Object { $_ | ConvertTo-Json -Compress }) | Set-Content -LiteralPath $path
        $v = Get-AudioStartupDiagnosticsWindow -LogPath $path -StartUtc $start -EndUtc $end -ExpectedTargetFrames $target
        if ($v.outcome -ne 'PASS' -or !$v.profileValidated) { throw "Declared target $target rejected: $($v | ConvertTo-Json -Depth 6)" }
        $checks++
        if ($target -ne 960) {
            $v = Get-AudioStartupDiagnosticsWindow -LogPath $path -StartUtc $start -EndUtc $end
            if ($v.profileValidated -or $v.outcome -eq 'PASS') { throw 'Undeclared target accepted' }
            $checks++
        }
        $rows[1].streamStartAvailableFrames = $target - 1
        $rows[2].streamStartAvailableFrames = $target - 1
        @($rows | ForEach-Object { $_ | ConvertTo-Json -Compress }) | Set-Content -LiteralPath $path
        $v = Get-AudioStartupDiagnosticsWindow -LogPath $path -StartUtc $start -EndUtc $end -ExpectedTargetFrames $target
        if ($v.outcome -ne 'FAIL') { throw 'Below-target first-read occupancy accepted' }
        $checks++
        # Start/end can agree while an intermediate row carries a stale profile.
        $rows[1].targetFrames = if($target -eq 1440){1200}else{1440}
        $rows[1].streamStartAvailableFrames = $rows[1].targetFrames
        $rows[2].streamStartAvailableFrames = $target
        @($rows | ForEach-Object { $_ | ConvertTo-Json -Compress }) | Set-Content -LiteralPath $path
        $v = Get-AudioStartupDiagnosticsWindow -LogPath $path -StartUtc $start -EndUtc $end -ExpectedTargetFrames $target
        if ($v.outcome -ne 'FAIL' -or $v.profileValidated -or $v.streamStartTelemetry.reasons -notcontains 'first_read_profile_target_or_callback_mismatch') {
            throw 'Mixed intermediate profile accepted'
        }
        $checks++
        $rows[1].targetFrames=$target
        $rows[1].streamStartAvailableFrames=$null
        @($rows | ForEach-Object { $_ | ConvertTo-Json -Compress }) | Set-Content -LiteralPath $path
        $v = Get-AudioStartupDiagnosticsWindow -LogPath $path -StartUtc $start -EndUtc $end -ExpectedTargetFrames $target
        if ($v.outcome -ne 'INCONCLUSIVE') { throw 'Missing first-read occupancy was not inconclusive' }
        $checks++
        $v = Get-FirmwareStartupPrefillDisposition -FullWindowFrames 960 -SteadyStateFrames 0 -PrefillWaitFrames 960 -HardUnderflowFrames 0 -TargetFrames $target -ExpectedTargetFrames $target -PrefillWaitEvents 2
        if ($v.disposition -ne 'ACCEPTED-STARTUP-PREFILL' -or $v.prefillAllowanceFrames -ne 960) { throw 'Original bounded prefill classification changed' }
        $checks++
        $v = Get-FirmwareStartupPrefillDisposition -FullWindowFrames 1200 -SteadyStateFrames 0 -PrefillWaitFrames 1200 -HardUnderflowFrames 0 -TargetFrames $target -ExpectedTargetFrames $target -PrefillWaitEvents 2
        if ($v.disposition -ne 'FAIL') { throw 'Larger ring target increased original silence allowance' }
        $checks++
        $v = Get-FirmwareStartupPrefillDisposition -FullWindowFrames 1 -SteadyStateFrames 0 -PrefillWaitFrames 0 -HardUnderflowFrames 1 -TargetFrames $target -ExpectedTargetFrames $target
        if ($v.disposition -ne 'FAIL') { throw 'Hard underflow accepted' }
        $checks++
    }
    [ordered]@{schema='widac-profile-policy-test-v1';outcome='PASS';checks=$checks;originalSilenceAllowanceFrames=960;hardwareAccess=$false} | ConvertTo-Json
} finally {
    Remove-Item -LiteralPath $path -ErrorAction SilentlyContinue
}

using System.Buffers.Binary;
using System.Diagnostics;
using System.Globalization;
using System.Text.Json;
using HidSharp;

internal static class HidDiagnostics
{
    private const int VendorId = 0x303A;
    private const int ProductId = 0x82D0;
    private const int PayloadBytes = 56;
    private const byte StatusReportId = 2;

    private sealed record WindowSample(DateTimeOffset ObservedUtc, string Role, int Version,
        ushort Sequence, Dictionary<string, uint> Counters);

    private sealed record FeatureProbeSample(
        string Role, ushort Flags, uint StatusTaskCycles, uint NotMountedSkips,
        uint NotReadySkips, uint ReportAttempts, uint ReportAccepted,
        uint ReportRejected, uint ReportCompleted, uint ReportFailed,
        uint LastLoopIntervalUs, uint MaxLoopIntervalUs,
        uint LastReportAttemptMs, uint LastReportCompleteMs, uint UptimeMs);

    private static readonly string[] SourceCounterNames =
    [
        "txUsbFrames", "txRingDropped", "txSourceUnderflow", "txDatagrams", "txSendErrors",
        "txSendWouldBlock", "txSendNoBuffer", "txSendOtherErrors", "txPeerJoinEvents", "txPeerLeaveEvents",
    ];

    private static readonly string[] SinkCounterNames =
    [
        "rxFrameDiscontinuities", "rxDuplicatePackets", "rxFuturePackets", "rxStalePackets",
        "rxSequenceResyncs", "rxDatagrams", "rxBadDatagrams", "rxAccepted", "rxMissingPackets",
        "rxUsbUnderflow", "rxRingDropped", "rxSessionResets",
    ];

    private const byte DiagnosticsFeatureReportId = 3;
    private const int DiagnosticsFeatureReportBytes = 56;

    private static uint ReadFeatureCounter(ReadOnlySpan<byte> payload, int index) =>
        BinaryPrimitives.ReadUInt32LittleEndian(payload.Slice(4 + index * 4, 4));

    private static FeatureProbeSample? ParseFeatureReport(ReadOnlySpan<byte> report)
    {
        if (report.Length < DiagnosticsFeatureReportBytes + 1 ||
            report[0] != DiagnosticsFeatureReportId) return null;
        var payload = report.Slice(1, DiagnosticsFeatureReportBytes);
        var version = payload[0];
        var roleCode = payload[1];
        if (version != 1 || roleCode is not (1 or 2)) return null;
        return new FeatureProbeSample(
            roleCode == 1 ? "source" : "sink",
            BinaryPrimitives.ReadUInt16LittleEndian(payload[2..]),
            ReadFeatureCounter(payload, 0), ReadFeatureCounter(payload, 1),
            ReadFeatureCounter(payload, 2), ReadFeatureCounter(payload, 3),
            ReadFeatureCounter(payload, 4), ReadFeatureCounter(payload, 5),
            ReadFeatureCounter(payload, 6), ReadFeatureCounter(payload, 7),
            ReadFeatureCounter(payload, 8), ReadFeatureCounter(payload, 9),
            ReadFeatureCounter(payload, 10), ReadFeatureCounter(payload, 11),
            ReadFeatureCounter(payload, 12));
    }

    private static WindowSample? ParseWindowSample(string line)
    {
        using var document = JsonDocument.Parse(line);
        var root = document.RootElement;
        if (!root.TryGetProperty("observedUtc", out var utcElement) ||
            !utcElement.TryGetDateTimeOffset(out var observedUtc) ||
            !root.TryGetProperty("role", out var roleElement) ||
            !root.TryGetProperty("version", out var versionElement) ||
            !root.TryGetProperty("reportSequence", out var sequenceElement)) return null;
        if (roleElement.ValueKind != JsonValueKind.String) return null;
        var role = roleElement.GetString();
        if (string.IsNullOrEmpty(role) || !versionElement.TryGetInt32(out var version) ||
            !sequenceElement.TryGetUInt16(out var sequence)) return null;
        var names = role switch { "source" => SourceCounterNames, "sink" => SinkCounterNames, _ => null };
        if (names is null || version != 2) return null;
        var counters = new Dictionary<string, uint>(names.Length, StringComparer.Ordinal);
        foreach (var name in names)
        {
            if (!root.TryGetProperty(name, out var value) || !value.TryGetUInt32(out var counter)) return null;
            counters.Add(name, counter);
        }
        return new WindowSample(observedUtc, role, version, sequence, counters);
    }

    internal static object AnalyzeWindowLines(IEnumerable<string> lines, DateTimeOffset startUtc,
        DateTimeOffset endUtc, double maximumBoundaryAgeMilliseconds = 250)
    {
        var samples = new List<WindowSample>();
        foreach (var line in lines)
        {
            if (string.IsNullOrWhiteSpace(line)) continue;
            try
            {
                var sample = ParseWindowSample(line);
                if (sample is not null) samples.Add(sample);
            }
            catch (JsonException) { }
        }
        samples.Sort((left, right) => left.ObservedUtc.CompareTo(right.ObservedUtc));
        var before = samples.LastOrDefault(sample => sample.ObservedUtc <= startUtc);
        var after = samples.FirstOrDefault(sample => sample.ObservedUtc >= endUtc);
        var reasons = new List<string>();
        if (endUtc <= startUtc) reasons.Add("invalid_window");
        if (before is null) reasons.Add("no_status_sample_at_or_before_start");
        if (after is null) reasons.Add("no_status_sample_at_or_after_end");
        var startAge = before is null ? (double?)null : (startUtc - before.ObservedUtc).TotalMilliseconds;
        var endAge = after is null ? (double?)null : (after.ObservedUtc - endUtc).TotalMilliseconds;
        if (startAge > maximumBoundaryAgeMilliseconds) reasons.Add("start_boundary_sample_too_old");
        if (endAge > maximumBoundaryAgeMilliseconds) reasons.Add("end_boundary_sample_too_late");
        if (before is not null && after is not null && before.Role != after.Role) reasons.Add("role_changed_within_window");

        var bounded = before is not null && after is not null && before.Role == after.Role;
        var selected = bounded
            ? samples.Where(sample => sample.ObservedUtc >= before!.ObservedUtc && sample.ObservedUtc <= after!.ObservedUtc).ToArray()
            : Array.Empty<WindowSample>();
        var sequenceGaps = 0;
        for (var index = 1; index < selected.Length; index++)
            if (selected[index].Sequence != unchecked((ushort)(selected[index - 1].Sequence + 1))) sequenceGaps++;
        if (sequenceGaps != 0) reasons.Add("hid_report_sequence_gap_in_window");
        var deltas = new Dictionary<string, uint>(StringComparer.Ordinal);
        if (bounded)
        {
            foreach (var name in before!.Counters.Keys)
                deltas[name] = unchecked(after!.Counters[name] - before.Counters[name]);
        }
        var pass = reasons.Count == 0;
        return new
        {
            schema = "widac-hid-counter-window-v1",
            outcome = pass ? "PASS" : "INCONCLUSIVE",
            role = bounded ? before!.Role : "unknown",
            requestedStartUtc = startUtc,
            requestedEndUtc = endUtc,
            maximumBoundaryAgeMilliseconds,
            startBoundaryAgeMilliseconds = startAge,
            endBoundaryAgeMilliseconds = endAge,
            sampledStartUtc = before?.ObservedUtc,
            sampledEndUtc = after?.ObservedUtc,
            sampledIntervalSeconds = bounded ? (after!.ObservedUtc - before!.ObservedUtc).TotalSeconds : (double?)null,
            statusReportsInBoundedInterval = selected.Length,
            statusSequenceGaps = sequenceGaps,
            counterDeltasIncludeBoundarySamples = true,
            counterDeltas = deltas,
            reasons,
        };
    }

    public static int AnalyzeWindow(string path, string startUtcText, string endUtcText)
    {
        if (!DateTimeOffset.TryParse(startUtcText, CultureInfo.InvariantCulture,
                DateTimeStyles.AssumeUniversal | DateTimeStyles.AdjustToUniversal, out var startUtc) ||
            !DateTimeOffset.TryParse(endUtcText, CultureInfo.InvariantCulture,
                DateTimeStyles.AssumeUniversal | DateTimeStyles.AdjustToUniversal, out var endUtc))
        {
            Console.Error.WriteLine("Start and end must be ISO-8601 UTC timestamps.");
            return 2;
        }
        var report = AnalyzeWindowLines(File.ReadLines(Path.GetFullPath(path)), startUtc, endUtc);
        Console.WriteLine(JsonSerializer.Serialize(report, new JsonSerializerOptions { WriteIndented = true }));
        using var result = JsonDocument.Parse(JsonSerializer.Serialize(report));
        return result.RootElement.GetProperty("outcome").GetString() == "PASS" ? 0 : 4;
    }

    private static int GetPayloadOffset(ReadOnlySpan<byte> report, int read)
    {
        if (read < 0 || read > report.Length) return -1;
        var offset = read == PayloadBytes ? 0 :
            read >= PayloadBytes + 1 && report[0] == StatusReportId ? 1 : -1;
        if (offset < 0 || report[offset] is not (1 or 2)) return -1;
        return offset;
    }

    private static string GetCaptureOutcome(long reports, int timeouts, int malformed, int sequenceGaps)
    {
        if (timeouts != 0 || malformed != 0 || sequenceGaps != 0) return "FAIL";
        return reports >= 2 ? "PASS" : "INCONCLUSIVE";
    }

    private static int GetCaptureExitCode(string outcome) => outcome == "PASS" ? 0 : 4;

    private static object MakeReadTimeoutRecord(DateTimeOffset observedUtc, double elapsedSeconds,
        int timeoutOrdinal, int consecutiveTimeouts, DateTimeOffset? lastReportUtc,
        double? lastReportElapsedSeconds) => new
    {
        eventType = "read_timeout",
        observedUtc,
        elapsedSeconds,
        timeoutOrdinal,
        consecutiveTimeouts,
        millisecondsSinceLastReport = lastReportElapsedSeconds.HasValue
            ? (double?)Math.Round((elapsedSeconds - lastReportElapsedSeconds.Value) * 1000.0, 3)
            : null,
        lastReportUtc,
        lastReportElapsedSeconds,
    };

    private static object MakeReadRecoveryRecord(DateTimeOffset observedUtc, double elapsedSeconds,
        ushort reportSequence, int consecutiveTimeouts, DateTimeOffset? lastReportUtc,
        double? lastReportElapsedSeconds) => new
    {
        eventType = "read_recovered",
        observedUtc,
        elapsedSeconds,
        reportSequence,
        consecutiveTimeoutsBeforeRecovery = consecutiveTimeouts,
        millisecondsSinceLastReport = lastReportElapsedSeconds.HasValue
            ? (double?)Math.Round((elapsedSeconds - lastReportElapsedSeconds.Value) * 1000.0, 3)
            : null,
        lastReportUtc,
    };

    public static int SelfCheck()
    {
        foreach (var version in new byte[] { 1, 2 })
        {
            var payload = new byte[PayloadBytes];
            payload[0] = version;
            payload[1] = 1;
            if (GetPayloadOffset(payload, payload.Length) != 0)
                return SelfCheckFailure($"Version {version} payload was rejected.");

            var numbered = new byte[PayloadBytes + 1];
            numbered[0] = StatusReportId;
            payload.CopyTo(numbered, 1);
            if (GetPayloadOffset(numbered, numbered.Length) != 1)
                return SelfCheckFailure($"Version {version} report-ID payload was rejected.");
        }

        var unsupported = new byte[PayloadBytes];
        unsupported[0] = 3;
        if (GetPayloadOffset(unsupported, unsupported.Length) >= 0)
            return SelfCheckFailure("Unsupported report version was accepted.");

        var wrongId = new byte[PayloadBytes + 1];
        wrongId[0] = 1;
        wrongId[1] = 2;
        if (GetPayloadOffset(wrongId, wrongId.Length) >= 0)
            return SelfCheckFailure("Unexpected HID report ID was accepted.");

        var featureReport = new byte[DiagnosticsFeatureReportBytes + 1];
        featureReport[0] = DiagnosticsFeatureReportId;
        featureReport[1] = 1;
        featureReport[2] = 2;
        BinaryPrimitives.WriteUInt16LittleEndian(featureReport.AsSpan(3), 3);
        BinaryPrimitives.WriteUInt32LittleEndian(featureReport.AsSpan(5), 42);
        BinaryPrimitives.WriteUInt32LittleEndian(featureReport.AsSpan(5 + 12 * 4), 123456);
        var parsedFeature = ParseFeatureReport(featureReport);
        if (parsedFeature is null || parsedFeature.Role != "sink" || parsedFeature.Flags != 3 ||
            parsedFeature.StatusTaskCycles != 42 || parsedFeature.UptimeMs != 123456 ||
            ParseFeatureReport(featureReport.AsSpan(1)) is not null)
            return SelfCheckFailure("Diagnostic HID feature report parsing accepted an invalid layout or lost fields.");

        if (GetCaptureOutcome(50, 0, 0, 0) != "PASS" ||
            GetCaptureOutcome(0, 5, 0, 0) != "FAIL" ||
            GetCaptureOutcome(20, 1, 0, 0) != "FAIL" ||
            GetCaptureOutcome(20, 0, 1, 0) != "FAIL" ||
            GetCaptureOutcome(20, 0, 0, 1) != "FAIL" ||
            GetCaptureOutcome(1, 0, 0, 0) != "INCONCLUSIVE")
            return SelfCheckFailure("HID capture verdict accepted a missing or discontinuous status stream.");

        var previousReportUtc = DateTimeOffset.Parse("2026-01-01T00:00:00.100Z", CultureInfo.InvariantCulture);
        var timeoutUtc = previousReportUtc.AddMilliseconds(1000);
        using var timeoutEvent = JsonDocument.Parse(JsonSerializer.Serialize(MakeReadTimeoutRecord(
            timeoutUtc, 1.1, 1, 1, previousReportUtc, 0.1)));
        if (timeoutEvent.RootElement.GetProperty("eventType").GetString() != "read_timeout" ||
            timeoutEvent.RootElement.GetProperty("consecutiveTimeouts").GetInt32() != 1 ||
            timeoutEvent.RootElement.GetProperty("millisecondsSinceLastReport").GetDouble() != 1000)
            return SelfCheckFailure("HID read timeout evidence omitted its timestamp or last-report interval.");
        var recoveryUtc = timeoutUtc.AddMilliseconds(225);
        using var recoveryEvent = JsonDocument.Parse(JsonSerializer.Serialize(MakeReadRecoveryRecord(
            recoveryUtc, 1.325, 7, 1, previousReportUtc, 0.1)));
        if (recoveryEvent.RootElement.GetProperty("eventType").GetString() != "read_recovered" ||
            recoveryEvent.RootElement.GetProperty("reportSequence").GetUInt16() != 7 ||
            recoveryEvent.RootElement.GetProperty("consecutiveTimeoutsBeforeRecovery").GetInt32() != 1 ||
            recoveryEvent.RootElement.GetProperty("millisecondsSinceLastReport").GetDouble() != 1225)
            return SelfCheckFailure("HID recovery evidence omitted its sequence or outage duration.");

        var windowStart = DateTimeOffset.Parse("2026-01-01T00:00:00.100Z", CultureInfo.InvariantCulture);
        var windowEnd = DateTimeOffset.Parse("2026-01-01T00:00:00.900Z", CultureInfo.InvariantCulture);
        string SourceReport(DateTimeOffset utc, ushort sequence, uint frames) => JsonSerializer.Serialize(new
        {
            observedUtc = utc,
            elapsedSeconds = 0.0,
            reportSequence = sequence,
            version = 2,
            role = "source",
            txUsbFrames = frames,
            txRingDropped = 0u,
            txSourceUnderflow = 0u,
            txDatagrams = 0u,
            txSendErrors = 0u,
            txSendWouldBlock = 0u,
            txSendNoBuffer = 0u,
            txSendOtherErrors = 0u,
            txPeerJoinEvents = 0u,
            txPeerLeaveEvents = 0u,
        });
        var windowLines = new[]
        {
            SourceReport(windowStart.AddMilliseconds(-100), 10, uint.MaxValue - 2),
            SourceReport(windowStart.AddMilliseconds(100), 11, uint.MaxValue - 1),
            SourceReport(windowEnd.AddMilliseconds(100), 12, 3),
        };
        using var windowCheck = JsonDocument.Parse(JsonSerializer.Serialize(
            AnalyzeWindowLines(windowLines, windowStart, windowEnd)));
        if (windowCheck.RootElement.GetProperty("outcome").GetString() != "PASS" ||
            windowCheck.RootElement.GetProperty("counterDeltas").GetProperty("txUsbFrames").GetUInt32() != 6 ||
            windowCheck.RootElement.GetProperty("startBoundaryAgeMilliseconds").GetDouble() != 100 ||
            windowCheck.RootElement.GetProperty("endBoundaryAgeMilliseconds").GetDouble() != 100)
            return SelfCheckFailure("HID counter-window analysis failed wraparound or boundary accounting.");
        using var missingBoundaryCheck = JsonDocument.Parse(JsonSerializer.Serialize(
            AnalyzeWindowLines(windowLines.Skip(1), windowStart, windowEnd)));
        if (missingBoundaryCheck.RootElement.GetProperty("outcome").GetString() != "INCONCLUSIVE")
            return SelfCheckFailure("HID counter-window analysis accepted a missing start boundary.");
        using var sequenceGapCheck = JsonDocument.Parse(JsonSerializer.Serialize(
            AnalyzeWindowLines(new[] { windowLines[0], windowLines[2] }, windowStart, windowEnd)));
        if (sequenceGapCheck.RootElement.GetProperty("outcome").GetString() != "INCONCLUSIVE" ||
            sequenceGapCheck.RootElement.GetProperty("statusSequenceGaps").GetInt32() != 1)
            return SelfCheckFailure("HID counter-window analysis accepted a report-sequence gap.");

        Console.WriteLine(JsonSerializer.Serialize(new
        {
            schema = "widac-hid-parser-self-check-v1",
            outcome = "PASS",
            acceptedVersions = new[] { 1, 2 },
            checkedReportId = StatusReportId,
            unsupportedVersionRejected = true,
            wrongReportIdRejected = true,
            missingReportsFail = true,
            timeoutsFail = true,
            timestampedTimeoutEventsChecked = true,
            readRecoveryEventsChecked = true,
            featureReportParserChecked = true,
            sequenceGapsFail = true,
            timestampedCounterWindowWraparoundChecked = true,
            missingCounterWindowBoundaryInconclusive = true,
            statusSequenceGapInWindowInconclusive = true,
        }));
        return 0;
    }

    private static int SelfCheckFailure(string reason)
    {
        Console.WriteLine(JsonSerializer.Serialize(new
        {
            schema = "widac-hid-parser-self-check-v1",
            outcome = "FAIL",
            reason,
        }));
        return 4;
    }

    public static int List()
    {
        var devices = DeviceList.Local.GetHidDevices(VendorId, ProductId).ToArray();
        foreach (var device in devices)
        {
            Console.WriteLine(JsonSerializer.Serialize(new
            {
                product = device.GetProductName(),
                manufacturer = device.GetManufacturer(),
                inputReportLength = device.GetMaxInputReportLength(),
                outputReportLength = device.GetMaxOutputReportLength(),
                serialOmitted = true,
                devicePathOmitted = true,
            }));
        }
        if (devices.Length == 0)
        {
            Console.WriteLine(JsonSerializer.Serialize(new
            {
                outcome = "NOT-RUN",
                reason = "No active WiDAC HID status interface is enumerated.",
                vendorId = $"0x{VendorId:X4}",
                productId = $"0x{ProductId:X4}",
            }));
            return 3;
        }
        return 0;
    }

    public static int ProbeFeature(string productContains, int seconds, int intervalMilliseconds,
        string outputPath)
    {
        if (string.IsNullOrWhiteSpace(productContains) || seconds is < 1 or > 3600 ||
            intervalMilliseconds is < 100 or > 60000) return 2;

        var matches = DeviceList.Local.GetHidDevices(VendorId, ProductId)
            .Where(d => (d.GetProductName() ?? "").Contains(productContains, StringComparison.OrdinalIgnoreCase))
            .ToArray();
        if (matches.Length != 1)
        {
            Console.Error.WriteLine(JsonSerializer.Serialize(new
            {
                outcome = "NOT-RUN",
                reason = "Expected one HID interface matching the role product name.",
                productContains,
                matches = matches.Select(d => new { product = d.GetProductName(), pathOmitted = true }),
            }));
            return 3;
        }

        var device = matches[0];
        if (!device.TryOpen(out var stream))
        {
            Console.Error.WriteLine(JsonSerializer.Serialize(new
            {
                outcome = "NOT-RUN",
                reason = "The selected HID feature interface could not be opened.",
                product = device.GetProductName(),
            }));
            return 3;
        }

        var fullPath = Path.GetFullPath(outputPath);
        Directory.CreateDirectory(Path.GetDirectoryName(fullPath)!);
        using (stream)
        using (var writer = new StreamWriter(new FileStream(fullPath, FileMode.Create,
                   FileAccess.Write, FileShare.Read)))
        {
            var reportBuffer = new byte[Math.Max(DiagnosticsFeatureReportBytes + 1,
                device.GetMaxFeatureReportLength())];
            var startedUtc = DateTimeOffset.UtcNow;
            var watch = Stopwatch.StartNew();
            var reportCount = 0;
            var readErrors = 0;
            var malformedReports = 0;
            FeatureProbeSample? firstSample = null;
            FeatureProbeSample? lastSample = null;
            while (watch.Elapsed < TimeSpan.FromSeconds(seconds))
            {
                var sampleStarted = watch.Elapsed;
                var sampleUtc = DateTimeOffset.UtcNow;
                var sampleElapsed = sampleStarted.TotalSeconds;
                Array.Clear(reportBuffer);
                reportBuffer[0] = DiagnosticsFeatureReportId;
                try
                {
                    stream.GetFeature(reportBuffer);
                    var sample = ParseFeatureReport(reportBuffer);
                    if (sample is null)
                    {
                        malformedReports++;
                        writer.WriteLine(JsonSerializer.Serialize(new
                        {
                            eventType = "feature_malformed",
                            observedUtc = sampleUtc,
                            elapsedSeconds = sampleElapsed,
                            reportId = DiagnosticsFeatureReportId,
                        }));
                    }
                    else
                    {
                        reportCount++;
                        firstSample ??= sample;
                        lastSample = sample;
                        writer.WriteLine(JsonSerializer.Serialize(new
                        {
                            eventType = "feature_report",
                            observedUtc = sampleUtc,
                            elapsedSeconds = sampleElapsed,
                            reportId = DiagnosticsFeatureReportId,
                            reportVersion = 1,
                            role = sample.Role,
                            flags = sample.Flags,
                            mounted = (sample.Flags & 1) != 0,
                            hidReady = (sample.Flags & 2) != 0,
                            statusTaskCycles = sample.StatusTaskCycles,
                            notMountedSkips = sample.NotMountedSkips,
                            notReadySkips = sample.NotReadySkips,
                            reportAttempts = sample.ReportAttempts,
                            reportAccepted = sample.ReportAccepted,
                            reportRejected = sample.ReportRejected,
                            reportCompleted = sample.ReportCompleted,
                            reportFailed = sample.ReportFailed,
                            lastLoopIntervalUs = sample.LastLoopIntervalUs,
                            maxLoopIntervalUs = sample.MaxLoopIntervalUs,
                            lastReportAttemptMs = sample.LastReportAttemptMs,
                            lastReportCompleteMs = sample.LastReportCompleteMs,
                            uptimeMs = sample.UptimeMs,
                        }));
                    }
                }
                catch (Exception exception)
                {
                    readErrors++;
                    writer.WriteLine(JsonSerializer.Serialize(new
                    {
                        eventType = "feature_read_error",
                        observedUtc = sampleUtc,
                        elapsedSeconds = sampleElapsed,
                        exceptionType = exception.GetType().Name,
                    }));
                }
                writer.Flush();
                var delay = intervalMilliseconds - (int)Math.Min(intervalMilliseconds,
                    (watch.Elapsed - sampleStarted).TotalMilliseconds);
                if (delay > 0) Thread.Sleep(delay);
            }
            watch.Stop();
            var controlReadOutcome = readErrors != 0 || malformedReports != 0
                ? "FAIL" : reportCount < 2 ? "INCONCLUSIVE" : "PASS";
            uint CounterDelta(Func<FeatureProbeSample, uint> select) =>
                firstSample is null || lastSample is null
                    ? 0 : unchecked(select(lastSample) - select(firstSample));
            var statusTaskCycleDelta = CounterDelta(sample => sample.StatusTaskCycles);
            var acceptedDelta = CounterDelta(sample => sample.ReportAccepted);
            var completedDelta = CounterDelta(sample => sample.ReportCompleted);
            var summary = new
            {
                schema = "widac-hid-feature-probe-v1",
                outcome = controlReadOutcome,
                outcomeScope = "EP0 HID GET_FEATURE control requests only; not interrupt-IN delivery or audio continuity.",
                product = device.GetProductName(),
                serialOmitted = true,
                devicePathOmitted = true,
                startedUtc,
                durationSeconds = watch.Elapsed.TotalSeconds,
                intervalMilliseconds,
                reportCount,
                readErrors,
                malformedReports,
                statusTaskCycleDelta,
                statusTaskProgressOutcome = firstSample is null || lastSample is null
                    ? "INCONCLUSIVE" : statusTaskCycleDelta != 0 ? "PASS" : "FAIL",
                reportAcceptedDelta = acceptedDelta,
                reportCompletionDelta = completedDelta,
                lastSampleFlags = lastSample?.Flags,
                rawReportsPath = Path.GetFileName(fullPath),
            };
            writer.WriteLine(JsonSerializer.Serialize(new { summary }));
            Console.WriteLine(JsonSerializer.Serialize(summary, new JsonSerializerOptions { WriteIndented = true }));
            return controlReadOutcome == "PASS" ? 0 : 4;
        }
    }

    public static int Capture(string productContains, int seconds, string outputPath)
    {
        if (string.IsNullOrWhiteSpace(productContains) || seconds is < 1 or > 3600)
            return 2;

        var matches = DeviceList.Local.GetHidDevices(VendorId, ProductId)
            .Where(d => (d.GetProductName() ?? "").Contains(productContains, StringComparison.OrdinalIgnoreCase))
            .ToArray();
        if (matches.Length != 1)
        {
            Console.Error.WriteLine(JsonSerializer.Serialize(new
            {
                outcome = "NOT-RUN",
                reason = "Expected one HID interface matching the role product name.",
                productContains,
                matches = matches.Select(d => new { product = d.GetProductName(), pathOmitted = true }),
            }));
            return 3;
        }

        var device = matches[0];
        var expectedRole = productContains.Contains("Source", StringComparison.OrdinalIgnoreCase) ? (byte)1 :
            productContains.Contains("Sink", StringComparison.OrdinalIgnoreCase) ? (byte)2 : (byte)0;
        if (!device.TryOpen(out var stream))
        {
            Console.Error.WriteLine(JsonSerializer.Serialize(new
            {
                outcome = "NOT-RUN",
                reason = "The selected HID status interface could not be opened.",
                product = device.GetProductName(),
            }));
            return 3;
        }

        var fullPath = Path.GetFullPath(outputPath);
        Directory.CreateDirectory(Path.GetDirectoryName(fullPath)!);
        using (stream)
        using (var writer = new StreamWriter(new FileStream(fullPath, FileMode.Create, FileAccess.Write, FileShare.Read)))
        {
            stream.ReadTimeout = 1000;
            var reportBuffer = new byte[Math.Max(PayloadBytes + 1, device.GetMaxInputReportLength())];
            var timeoutCount = 0;
            var consecutiveTimeouts = 0;
            var maxConsecutiveTimeouts = 0;
            var malformedCount = 0;
            var sequenceGaps = 0;
            ushort? previousSequence = null;
            byte? reportVersion = null;
            byte? role = null;
            uint[]? firstCounters = null;
            uint[]? lastCounters = null;
            long reportCount = 0;
            DateTimeOffset? lastReportUtc = null;
            double? lastReportElapsedSeconds = null;
            var startUtc = DateTimeOffset.UtcNow;
            var watch = Stopwatch.StartNew();
            while (watch.Elapsed < TimeSpan.FromSeconds(seconds))
            {
                int read;
                try
                {
                    read = stream.Read(reportBuffer, 0, reportBuffer.Length);
                }
                catch (TimeoutException)
                {
                    timeoutCount++;
                    consecutiveTimeouts++;
                    maxConsecutiveTimeouts = Math.Max(maxConsecutiveTimeouts, consecutiveTimeouts);
                    var timeoutUtc = DateTimeOffset.UtcNow;
                    var timeoutElapsedSeconds = watch.Elapsed.TotalSeconds;
                    writer.WriteLine(JsonSerializer.Serialize(MakeReadTimeoutRecord(timeoutUtc,
                        timeoutElapsedSeconds, timeoutCount, consecutiveTimeouts, lastReportUtc,
                        lastReportElapsedSeconds)));
                    writer.Flush();
                    continue;
                }
                catch (IOException) when (watch.Elapsed >= TimeSpan.FromSeconds(seconds))
                {
                    break;
                }

                var offset = GetPayloadOffset(reportBuffer, read);
                if (offset < 0)
                {
                    malformedCount++;
                    continue;
                }

                var payload = reportBuffer.AsSpan(offset, PayloadBytes);
                var currentVersion = payload[0];
                var currentRole = payload[1];
                if (currentVersion is not (1 or 2) || (reportVersion.HasValue && reportVersion != currentVersion))
                {
                    malformedCount++;
                    continue;
                }
                reportVersion ??= currentVersion;
                var sequence = BinaryPrimitives.ReadUInt16LittleEndian(payload[2..]);
                if (previousSequence.HasValue && sequence != (ushort)(previousSequence.Value + 1))
                    sequenceGaps++;
                previousSequence = sequence;
                role ??= currentRole;
                if (role != currentRole || (expectedRole != 0 && currentRole != expectedRole)) malformedCount++;

                var counters = new uint[12];
                for (var i = 0; i < counters.Length; i++)
                    counters[i] = BinaryPrimitives.ReadUInt32LittleEndian(payload.Slice(4 + i * 4, 4));
                firstCounters ??= counters;
                lastCounters = counters;
                var ringFrames = BinaryPrimitives.ReadUInt16LittleEndian(payload[52..]);
                var correctionPpm = BinaryPrimitives.ReadInt16LittleEndian(payload[54..]);
                var reportUtc = DateTimeOffset.UtcNow;
                var reportElapsedSeconds = watch.Elapsed.TotalSeconds;
                if (consecutiveTimeouts != 0)
                {
                    writer.WriteLine(JsonSerializer.Serialize(MakeReadRecoveryRecord(reportUtc,
                        reportElapsedSeconds, sequence, consecutiveTimeouts, lastReportUtc,
                        lastReportElapsedSeconds)));
                }
                consecutiveTimeouts = 0;
                lastReportUtc = reportUtc;
                lastReportElapsedSeconds = reportElapsedSeconds;
                object record = currentVersion == 1
                    ? new
                    {
                        observedUtc = reportUtc,
                        elapsedSeconds = reportElapsedSeconds,
                        reportSequence = sequence,
                        version = currentVersion,
                        role = currentRole == 1 ? "source" : currentRole == 2 ? "sink" : "unknown",
                        txUsbFrames = counters[0], txRingDropped = counters[1], txSourceUnderflow = counters[2],
                        txDatagrams = counters[3], txSendErrors = counters[4], rxDatagrams = counters[5],
                        rxBadDatagrams = counters[6], rxAccepted = counters[7], rxMissingPackets = counters[8],
                        rxUsbUnderflow = counters[9], rxRingDropped = counters[10], rxSessionResets = counters[11],
                        audioRingFrames = ringFrames, audioAsrcCorrectionPpm = correctionPpm,
                        payloadHex = Convert.ToHexString(payload).ToLowerInvariant(),
                    }
                    : currentRole == 1
                    ? new
                    {
                        observedUtc = reportUtc,
                        elapsedSeconds = reportElapsedSeconds,
                        reportSequence = sequence,
                        version = currentVersion,
                        role = "source",
                        txUsbFrames = counters[0], txRingDropped = counters[1], txSourceUnderflow = counters[2],
                        txDatagrams = counters[3], txSendErrors = counters[4],
                        txPeerAssociated = counters[5] != 0, txLastSendErrno = counters[6],
                        txSendWouldBlock = counters[7], txSendNoBuffer = counters[8], txSendOtherErrors = counters[9],
                        txPeerJoinEvents = counters[10], txPeerLeaveEvents = counters[11],
                        audioRingFrames = ringFrames, audioAsrcCorrectionPpm = correctionPpm,
                        payloadHex = Convert.ToHexString(payload).ToLowerInvariant(),
                    }
                    : new
                    {
                        observedUtc = reportUtc,
                        elapsedSeconds = reportElapsedSeconds,
                        reportSequence = sequence,
                        version = currentVersion,
                        role = "sink",
                        rxFrameDiscontinuities = counters[0], rxDuplicatePackets = counters[1],
                        rxFuturePackets = counters[2], rxStalePackets = counters[3], rxSequenceResyncs = counters[4],
                        rxDatagrams = counters[5], rxBadDatagrams = counters[6], rxAccepted = counters[7],
                        rxMissingPackets = counters[8], rxUsbUnderflow = counters[9],
                        rxRingDropped = counters[10], rxSessionResets = counters[11],
                        audioRingFrames = ringFrames, audioAsrcCorrectionPpm = correctionPpm,
                        payloadHex = Convert.ToHexString(payload).ToLowerInvariant(),
                    };
                writer.WriteLine(JsonSerializer.Serialize(record));
                reportCount++;
            }
            watch.Stop();
            var stoppedUtc = DateTimeOffset.UtcNow;

            uint Delta(int index) => firstCounters is null || lastCounters is null
                ? 0 : unchecked(lastCounters[index] - firstCounters[index]);
            object counterDeltas = reportVersion == 2 && role == 1
                ? new
                {
                    txUsbFrames = Delta(0), txRingDropped = Delta(1), txSourceUnderflow = Delta(2),
                    txDatagrams = Delta(3), txSendErrors = Delta(4), txPeerAssociated = lastCounters is not null && lastCounters[5] != 0,
                    txLastSendErrno = lastCounters is null ? 0 : lastCounters[6],
                    txSendWouldBlock = Delta(7), txSendNoBuffer = Delta(8), txSendOtherErrors = Delta(9),
                    txPeerJoinEvents = Delta(10), txPeerLeaveEvents = Delta(11),
                }
                : reportVersion == 2 && role == 2
                ? new
                {
                    rxFrameDiscontinuities = Delta(0), rxDuplicatePackets = Delta(1),
                    rxFuturePackets = Delta(2), rxStalePackets = Delta(3), rxSequenceResyncs = Delta(4),
                    rxDatagrams = Delta(5), rxBadDatagrams = Delta(6), rxAccepted = Delta(7),
                    rxMissingPackets = Delta(8), rxUsbUnderflow = Delta(9),
                    rxRingDropped = Delta(10), rxSessionResets = Delta(11),
                }
                : new
                {
                    txUsbFrames = Delta(0), txRingDropped = Delta(1), txSourceUnderflow = Delta(2),
                    txDatagrams = Delta(3), txSendErrors = Delta(4), rxDatagrams = Delta(5),
                    rxBadDatagrams = Delta(6), rxAccepted = Delta(7), rxMissingPackets = Delta(8),
                    rxUsbUnderflow = Delta(9), rxRingDropped = Delta(10), rxSessionResets = Delta(11),
                };
            var outcome = GetCaptureOutcome(reportCount, timeoutCount, malformedCount, sequenceGaps);
            var summary = new
            {
                schema = "widac-hid-status-capture-v1",
                outcome,
                product = device.GetProductName(),
                role = role == 1 ? "source" : role == 2 ? "sink" : "unknown",
                serialOmitted = true,
                devicePathOmitted = true,
                startedUtc = startUtc,
                stoppedUtc,
                durationSeconds = watch.Elapsed.TotalSeconds,
                statusReports = reportCount,
                reportVersion,
                inputTimeouts = timeoutCount,
                maxConsecutiveInputTimeouts = maxConsecutiveTimeouts,
                consecutiveInputTimeoutsAtStop = consecutiveTimeouts,
                lastStatusUtc = lastReportUtc,
                lastStatusElapsedSeconds = lastReportElapsedSeconds,
                millisecondsSinceLastStatusAtStop = lastReportUtc.HasValue
                    ? (double?)Math.Round((watch.Elapsed.TotalSeconds - lastReportElapsedSeconds!.Value) * 1000.0, 3)
                    : null,
                malformedReports = malformedCount,
                statusSequenceGaps = sequenceGaps,
                counterDeltas,
                rawReportsPath = Path.GetFileName(fullPath),
            };
            writer.WriteLine(JsonSerializer.Serialize(new { summary }));
            Console.WriteLine(JsonSerializer.Serialize(summary, new JsonSerializerOptions { WriteIndented = true }));
            return GetCaptureExitCode(outcome);
        }
    }
}

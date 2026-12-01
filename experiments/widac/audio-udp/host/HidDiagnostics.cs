using System.Buffers.Binary;
using System.Diagnostics;
using System.Globalization;
using System.Security.Cryptography;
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

    private sealed record WifiProbeSample(
        string Role, string Mode, byte Channel, ushort Flags, ushort ApClientCount,
        uint LocalIpv4, ushort LocalUdpPort, ushort PeerUdpPort, uint PeerIpv4,
        uint ApBssidHash32, uint StationMacHash32, uint LastUdpEventMs,
        uint UdpWorkerHeartbeatMs, uint WifiJoinEvents, uint WifiLeaveEvents,
        uint SocketErrors, uint LastSocketErrno, short RssiDbm, ushort SamplePeriodMs);

    private sealed record AudioDiagnosticsSample(
        string Role, ushort Flags, uint UptimeMs, uint LastUnderflowUptimeMs,
        ushort LastUnderflowAvailableFrames, ushort LastUnderflowCallbackFrames,
        ushort LastUnderflowMissingFrames, ushort RingCurrentFrames, ushort RingMinFrames,
        ushort RingMaxFrames, ushort JitterCurrentPackets, ushort JitterMinPackets,
        ushort JitterMaxPackets, ushort CallbackLastUs, ushort CallbackMaxUs,
        ushort PlayoutLastIntervalUs, ushort PlayoutMaxIntervalUs,
        ushort PlayoutLastWorkUs, ushort PlayoutMaxWorkUs,
        ushort PacketLastInterarrivalUs, ushort PacketMaxInterarrivalUs,
        uint UnderflowEventCount, uint UnderflowFrames, ushort LastUnderflowReason);

    private sealed record AudioStartupDiagnosticsSample(
        byte Version, string Role, ushort Flags, uint UptimeMs, uint PrefillWaitFrames,
        uint PrefillWaitEvents, uint HardUnderflowFrames, uint HardUnderflowEvents,
        uint SessionResetSilenceFrames, uint SessionResetSilenceEvents,
        uint LastPrefillUptimeMs, uint LastHardUnderflowUptimeMs,
        uint LastSessionResetSilenceUptimeMs, ushort TargetFrames,
        ushort CallbackFrames, ushort RingCurrentFrames, ushort JitterCurrentPackets,
        ushort StreamStartAvailableFrames, short StreamStartCorrectionPpm,
        uint StreamPrefillTrimmedFrames, ushort? StreamStartGeneration);

    private sealed record UsbTransportDiagnosticsSample(
        byte Version, string Role, ushort Flags, uint UptimeMs,
        uint DcdCompleteCount, uint EventReceivedCount, uint EventQueuedCount,
        uint EventQueueFailedCount, uint EventDispatchedCount, uint AppReportCompletedCount,
        uint LastEventLength, uint LastEventResult);

    private sealed record UnderflowTraceEvent(
        uint UptimeMs, ushort MissingFrames, ushort AvailableFrames, ushort CallbackFrames,
        ushort RingReadIndex, ushort RingWriteIndex, ushort AsrcPhaseQ16,
        short AsrcCorrectionPpm, ushort PacketAgeUs, byte JitterQueued,
        byte LastPlayoutResult, uint ExpectedSequenceLow24);

    private sealed record UnderflowTraceSample(
        byte Version, string Role, ushort TotalEventsLow16, ushort OverwrittenEventsLow16,
        IReadOnlyList<UnderflowTraceEvent> Events);

    private sealed record ObservedAudioStartupDiagnosticsSample(
        DateTimeOffset ObservedUtc, double ElapsedSeconds, AudioStartupDiagnosticsSample Sample);

    private sealed record WifiFeatureProbeResult(
        WifiProbeSample? Sample, string? ErrorType, int? ErrorHResult);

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
    private const byte WifiDiagnosticsFeatureReportId = 4;
    private const byte AudioDiagnosticsFeatureReportId = 5;
    private const byte AudioStartupDiagnosticsFeatureReportId = 6;
    private const byte UsbTransportDiagnosticsFeatureReportId = 7;
    private const byte UnderflowTraceFeatureReportId = 8;
    private const int UsbTransportDiagnosticsFeatureReportBytes = 56;
    private const int UnderflowTraceCapacity = 2;
    private const int DiagnosticsFeatureReportBytes = 56;
    private const int DiagnosticsFeatureReportWireBytes = DiagnosticsFeatureReportBytes + 1;

    private static bool SupportsDiagnosticsFeatureReport(int maxFeatureReportLength) =>
        maxFeatureReportLength >= DiagnosticsFeatureReportWireBytes;

    private static int CountDiagnosticsFeatureCandidates(IEnumerable<int> featureReportLengths) =>
        featureReportLengths.Count(SupportsDiagnosticsFeatureReport);

    private static string? GetPnpInstanceId(string devicePath)
    {
        if (string.IsNullOrWhiteSpace(devicePath) ||
            !devicePath.StartsWith(@"\\?\", StringComparison.OrdinalIgnoreCase)) return null;
        var parts = devicePath[4..].Split('#');
        if (parts.Length < 3 || !parts[0].Equals("HID", StringComparison.OrdinalIgnoreCase)) return null;
        return $@"HID\{parts[1]}\{parts[2]}";
    }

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

    private static WifiProbeSample? ParseWifiFeatureReport(ReadOnlySpan<byte> report)
    {
        if (report.Length < DiagnosticsFeatureReportBytes + 1 ||
            report[0] != WifiDiagnosticsFeatureReportId) return null;
        var payload = report.Slice(1, DiagnosticsFeatureReportBytes);
        var version = payload[0];
        var roleCode = payload[1];
        if (version != 1 || roleCode is not (1 or 2) || payload[2] > 2) return null;
        var mode = payload[2] switch { 1 => "ap", 2 => "station", _ => "unknown" };
        return new WifiProbeSample(
            roleCode == 1 ? "source" : "sink", mode, payload[3],
            BinaryPrimitives.ReadUInt16LittleEndian(payload[4..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[6..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[8..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[12..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[14..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[16..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[20..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[24..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[28..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[32..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[36..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[40..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[44..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[48..]),
            BinaryPrimitives.ReadInt16LittleEndian(payload[52..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[54..]));
    }

    private static AudioDiagnosticsSample? ParseAudioDiagnosticsFeatureReport(ReadOnlySpan<byte> report)
    {
        if (report.Length < DiagnosticsFeatureReportBytes + 1 ||
            report[0] != AudioDiagnosticsFeatureReportId) return null;
        var payload = report.Slice(1, DiagnosticsFeatureReportBytes);
        var version = payload[0];
        var roleCode = payload[1];
        if (version != 1 || roleCode is not (1 or 2)) return null;
        return new AudioDiagnosticsSample(
            roleCode == 1 ? "source" : "sink",
            BinaryPrimitives.ReadUInt16LittleEndian(payload[2..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[4..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[8..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[12..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[14..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[16..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[18..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[20..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[22..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[24..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[26..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[28..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[30..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[32..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[34..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[36..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[38..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[40..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[42..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[44..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[46..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[50..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[54..]));
    }

    private static AudioStartupDiagnosticsSample? ParseAudioStartupDiagnosticsFeatureReport(
        ReadOnlySpan<byte> report)
    {
        if (report.Length < DiagnosticsFeatureReportBytes + 1 ||
            report[0] != AudioStartupDiagnosticsFeatureReportId) return null;
        var payload = report.Slice(1, DiagnosticsFeatureReportBytes);
        var version = payload[0];
        var roleCode = payload[1];
        if (version is not (1 or 2 or 3 or 4) || roleCode is not (1 or 2)) return null;
        var role = roleCode == 1 ? "source" : "sink";
        var flags = BinaryPrimitives.ReadUInt16LittleEndian(payload[2..]);
        var uptimeMs = BinaryPrimitives.ReadUInt32LittleEndian(payload[4..]);
        var prefillWaitFrames = BinaryPrimitives.ReadUInt32LittleEndian(payload[8..]);
        var prefillWaitEvents = BinaryPrimitives.ReadUInt32LittleEndian(payload[12..]);
        var hardUnderflowFrames = BinaryPrimitives.ReadUInt32LittleEndian(payload[16..]);
        var hardUnderflowEvents = BinaryPrimitives.ReadUInt32LittleEndian(payload[20..]);
        if (version == 1)
        {
            // R20 v1 had no separate counter for the intentional one-callback
            // silence used when clearing a Wi-Fi session generation.
            return new AudioStartupDiagnosticsSample(
                version, role, flags, uptimeMs, prefillWaitFrames, prefillWaitEvents,
                hardUnderflowFrames, hardUnderflowEvents,
                0, 0,
                BinaryPrimitives.ReadUInt32LittleEndian(payload[24..]),
                BinaryPrimitives.ReadUInt32LittleEndian(payload[28..]),
                0,
                BinaryPrimitives.ReadUInt16LittleEndian(payload[40..]),
                BinaryPrimitives.ReadUInt16LittleEndian(payload[42..]),
                BinaryPrimitives.ReadUInt16LittleEndian(payload[44..]),
                BinaryPrimitives.ReadUInt16LittleEndian(payload[46..]),
                0, 0,
                0, null);
        }
        if (version == 2)
        {
            return new AudioStartupDiagnosticsSample(
                version, role, flags, uptimeMs, prefillWaitFrames, prefillWaitEvents,
                hardUnderflowFrames, hardUnderflowEvents,
                BinaryPrimitives.ReadUInt32LittleEndian(payload[24..]),
                BinaryPrimitives.ReadUInt32LittleEndian(payload[28..]),
                BinaryPrimitives.ReadUInt32LittleEndian(payload[32..]),
                BinaryPrimitives.ReadUInt32LittleEndian(payload[36..]),
                BinaryPrimitives.ReadUInt32LittleEndian(payload[40..]),
                BinaryPrimitives.ReadUInt16LittleEndian(payload[44..]),
                BinaryPrimitives.ReadUInt16LittleEndian(payload[46..]),
                BinaryPrimitives.ReadUInt16LittleEndian(payload[48..]),
                BinaryPrimitives.ReadUInt16LittleEndian(payload[50..]),
                0, 0, 0, null);
        }
        return new AudioStartupDiagnosticsSample(
            version, role, flags, uptimeMs, prefillWaitFrames, prefillWaitEvents,
            hardUnderflowFrames, hardUnderflowEvents,
            BinaryPrimitives.ReadUInt32LittleEndian(payload[24..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[28..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[32..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[36..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[40..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[44..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[46..]),
            0, 0,
            BinaryPrimitives.ReadUInt16LittleEndian(payload[48..]),
            BinaryPrimitives.ReadInt16LittleEndian(payload[50..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[52..]),
            version >= 4 ? (ushort)(flags >> 2) : null);
    }

    private static UsbTransportDiagnosticsSample? ParseUsbTransportDiagnosticsFeatureReport(
        ReadOnlySpan<byte> report)
    {
        if (report.Length < UsbTransportDiagnosticsFeatureReportBytes + 1 ||
            report[0] != UsbTransportDiagnosticsFeatureReportId) return null;
        var payload = report.Slice(1, UsbTransportDiagnosticsFeatureReportBytes);
        var version = payload[0];
        var roleCode = payload[1];
        if (version != 1 || roleCode is not (1 or 2)) return null;
        return new UsbTransportDiagnosticsSample(
            version, roleCode == 1 ? "source" : "sink",
            BinaryPrimitives.ReadUInt16LittleEndian(payload[2..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[4..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[8..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[12..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[16..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[20..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[24..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[28..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[32..]),
            BinaryPrimitives.ReadUInt32LittleEndian(payload[36..]));
    }

    private static UnderflowTraceSample? ParseUnderflowTraceFeatureReport(ReadOnlySpan<byte> report)
    {
        if (report.Length < DiagnosticsFeatureReportBytes + 1 ||
            report[0] != UnderflowTraceFeatureReportId) return null;
        var payload = report.Slice(1, DiagnosticsFeatureReportBytes);
        var version = payload[0];
        var roleCode = payload[1];
        var count = payload[2];
        if (version != 1 || roleCode is not (1 or 2) || count > UnderflowTraceCapacity || payload[3] != 0)
            return null;
        var events = new List<UnderflowTraceEvent>(count);
        for (var index = 0; index < count; index++)
        {
            var entry = payload.Slice(8 + index * 24, 24);
            if (entry[23] != 0 || (entry[8] & 0xF0) != 0 || entry[19] > 2)
                return null;
            var missingFrames = (ushort)(entry[4] | ((entry[5] & 0x0F) << 8));
            var availableFrames = (ushort)((entry[5] >> 4) | (entry[6] << 4));
            var callbackFrames = (ushort)(entry[7] | ((entry[8] & 0x0F) << 8));
            var ringReadIndex = (ushort)(entry[9] | ((entry[10] & 0x0F) << 8));
            var ringWriteIndex = (ushort)((entry[10] >> 4) | (entry[11] << 4));
            var expectedSequenceLow24 = (uint)(entry[20] | (entry[21] << 8) | (entry[22] << 16));
            events.Add(new UnderflowTraceEvent(
                BinaryPrimitives.ReadUInt32LittleEndian(entry),
                missingFrames, availableFrames, callbackFrames,
                ringReadIndex, ringWriteIndex,
                BinaryPrimitives.ReadUInt16LittleEndian(entry[12..]),
                BinaryPrimitives.ReadInt16LittleEndian(entry[14..]),
                BinaryPrimitives.ReadUInt16LittleEndian(entry[16..]),
                entry[18], entry[19], expectedSequenceLow24));
        }
        return new UnderflowTraceSample(version, roleCode == 1 ? "source" : "sink",
            BinaryPrimitives.ReadUInt16LittleEndian(payload[4..]),
            BinaryPrimitives.ReadUInt16LittleEndian(payload[6..]), events);
    }

    private static string GetUnderflowTraceReadOutcome(bool requested, int reportCount,
        int readErrors, int malformedReports) => !requested ? "NOT-RUN" :
        readErrors != 0 || malformedReports != 0 ? "REPORT-READ-FAIL" :
        reportCount >= 2 ? "REPORT-READ-PASS" :
        reportCount == 0 ? "REPORT-READ-NOT-SUPPORTED" : "REPORT-READ-INCONCLUSIVE";

    private static bool HasUnderflowTraceEvents(UnderflowTraceSample? sample) =>
        sample is not null && (sample.Events.Count != 0 || sample.TotalEventsLow16 != 0);

    private static WifiFeatureProbeResult ProbeWifiFeatureReport(
        HidSharp.HidDevice device, int featureReportLength, string expectedRole)
    {
        if (!SupportsDiagnosticsFeatureReport(featureReportLength))
            return new WifiFeatureProbeResult(null, "FeatureReportTooShort", null);
        if (!device.TryOpen(out var stream))
            return new WifiFeatureProbeResult(null, "OpenFailed", null);

        using (stream)
        {
            var report = new byte[Math.Max(DiagnosticsFeatureReportWireBytes, featureReportLength)];
            report[0] = WifiDiagnosticsFeatureReportId;
            try
            {
                stream.GetFeature(report);
                var sample = ParseWifiFeatureReport(report);
                if (sample is null || sample.Role != expectedRole)
                    return new WifiFeatureProbeResult(null, "MalformedOrWrongRole", null);
                return new WifiFeatureProbeResult(sample, null, null);
            }
            catch (Exception exception)
            {
                return new WifiFeatureProbeResult(null, exception.GetType().Name, exception.HResult);
            }
        }
    }

    private static string? ExpectedRoleFromProduct(string? productName) =>
        productName?.Contains("Source", StringComparison.OrdinalIgnoreCase) == true ? "source" :
        productName?.Contains("Sink", StringComparison.OrdinalIgnoreCase) == true ? "sink" : null;

    private static bool IsWifiFeatureReportForRole(ReadOnlySpan<byte> report, string expectedRole) =>
        ParseWifiFeatureReport(report)?.Role == expectedRole;

    private static string CombineFeatureProbeOutcomes(string statusOutcome, string wifiOutcome) =>
        statusOutcome == "FAIL" || wifiOutcome == "FAIL" ? "FAIL" :
        statusOutcome == "INCONCLUSIVE" || wifiOutcome == "INCONCLUSIVE" ? "INCONCLUSIVE" : "PASS";

    private static string GetOptionalUsbTransportDiagnosticsOutcome(bool requested,
        int reportCount, int readErrors, int malformedReports)
    {
        if (!requested) return "NOT-RUN";
        if (malformedReports > 0) return "FAIL";
        if (readErrors > 0) return "INCONCLUSIVE";
        if (reportCount == 0) return "NOT-SUPPORTED";
        return reportCount >= 2 ? "PASS" : "INCONCLUSIVE";
    }

    private static uint GetUsbTransportCounterDelta(uint first, uint last) => unchecked(last - first);

    private static string FormatIpv4(uint address) =>
        $"{(address >> 24) & 0xFF}.{(address >> 16) & 0xFF}.{(address >> 8) & 0xFF}.{address & 0xFF}";

    private static string FormatIdentifierPseudonym(uint identifierHash, byte[] salt)
    {
        Span<byte> input = stackalloc byte[sizeof(uint)];
        BinaryPrimitives.WriteUInt32LittleEndian(input, identifierHash);
        var digest = HMACSHA256.HashData(salt, input);
        return Convert.ToHexString(digest.AsSpan(0, 8));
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

        var wifiReport = new byte[DiagnosticsFeatureReportBytes + 1];
        wifiReport[0] = WifiDiagnosticsFeatureReportId;
        wifiReport[1] = 1;
        wifiReport[2] = 2;
        wifiReport[3] = 2;
        wifiReport[4] = 11;
        BinaryPrimitives.WriteUInt16LittleEndian(wifiReport.AsSpan(5), 0x003F);
        BinaryPrimitives.WriteUInt16LittleEndian(wifiReport.AsSpan(7), 1);
        BinaryPrimitives.WriteUInt32LittleEndian(wifiReport.AsSpan(9), 0xC0A80402);
        BinaryPrimitives.WriteUInt16LittleEndian(wifiReport.AsSpan(13), 49000);
        BinaryPrimitives.WriteUInt16LittleEndian(wifiReport.AsSpan(15), 49152);
        BinaryPrimitives.WriteUInt32LittleEndian(wifiReport.AsSpan(17), 0xC0A80401);
        BinaryPrimitives.WriteUInt32LittleEndian(wifiReport.AsSpan(21), 0x12345678);
        BinaryPrimitives.WriteUInt32LittleEndian(wifiReport.AsSpan(25), 0x90ABCDEF);
        BinaryPrimitives.WriteUInt32LittleEndian(wifiReport.AsSpan(29), 1000);
        BinaryPrimitives.WriteUInt32LittleEndian(wifiReport.AsSpan(33), 1100);
        BinaryPrimitives.WriteUInt32LittleEndian(wifiReport.AsSpan(37), 9);
        BinaryPrimitives.WriteUInt32LittleEndian(wifiReport.AsSpan(41), 3);
        BinaryPrimitives.WriteUInt32LittleEndian(wifiReport.AsSpan(45), 4);
        BinaryPrimitives.WriteUInt32LittleEndian(wifiReport.AsSpan(49), 123);
        BinaryPrimitives.WriteInt16LittleEndian(wifiReport.AsSpan(53), -42);
        BinaryPrimitives.WriteUInt16LittleEndian(wifiReport.AsSpan(55), 1000);
        var parsedWifi = ParseWifiFeatureReport(wifiReport);
        if (parsedWifi is null || parsedWifi.Role != "sink" || parsedWifi.Mode != "station" ||
            parsedWifi.Channel != 11 || parsedWifi.ApClientCount != 1 ||
            parsedWifi.LocalIpv4 != 0xC0A80402 || parsedWifi.PeerIpv4 != 0xC0A80401 ||
            parsedWifi.LocalUdpPort != 49000 || parsedWifi.PeerUdpPort != 49152 ||
            parsedWifi.ApBssidHash32 != 0x12345678 || parsedWifi.StationMacHash32 != 0x90ABCDEF ||
            parsedWifi.LastUdpEventMs != 1000 || parsedWifi.UdpWorkerHeartbeatMs != 1100 ||
            parsedWifi.WifiJoinEvents != 9 || parsedWifi.WifiLeaveEvents != 3 ||
            parsedWifi.SocketErrors != 4 || parsedWifi.LastSocketErrno != 123 ||
            parsedWifi.RssiDbm != -42 || parsedWifi.SamplePeriodMs != 1000 ||
            FormatIpv4(parsedWifi.LocalIpv4) != "192.168.4.2" ||
            ParseWifiFeatureReport(wifiReport.AsSpan(1)) is not null ||
            !IsWifiFeatureReportForRole(wifiReport, "sink") ||
            IsWifiFeatureReportForRole(wifiReport, "source"))
            return SelfCheckFailure("Wi-Fi diagnostic Feature report parsing lost fields or accepted an invalid layout.");

        var audioReport = new byte[DiagnosticsFeatureReportBytes + 1];
        audioReport[0] = AudioDiagnosticsFeatureReportId;
        audioReport[1] = 1;
        audioReport[2] = 2;
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(3), 3);
        BinaryPrimitives.WriteUInt32LittleEndian(audioReport.AsSpan(5), 123456);
        BinaryPrimitives.WriteUInt32LittleEndian(audioReport.AsSpan(9), 123400);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(13), 24);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(15), 240);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(17), 216);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(19), 720);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(21), 240);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(23), 1920);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(25), 4);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(27), 0);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(29), 8);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(31), 180);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(33), 320);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(35), 5000);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(37), 5200);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(39), 300);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(41), 420);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(43), 5000);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(45), 12000);
        BinaryPrimitives.WriteUInt32LittleEndian(audioReport.AsSpan(47), 7);
        BinaryPrimitives.WriteUInt32LittleEndian(audioReport.AsSpan(51), 456);
        BinaryPrimitives.WriteUInt16LittleEndian(audioReport.AsSpan(55), 2);
        var parsedAudio = ParseAudioDiagnosticsFeatureReport(audioReport);
        if (parsedAudio is null || parsedAudio.Role != "sink" || parsedAudio.Flags != 3 ||
            parsedAudio.UptimeMs != 123456 || parsedAudio.LastUnderflowUptimeMs != 123400 ||
            parsedAudio.LastUnderflowAvailableFrames != 24 ||
            parsedAudio.LastUnderflowCallbackFrames != 240 ||
            parsedAudio.LastUnderflowMissingFrames != 216 || parsedAudio.LastUnderflowReason != 2 ||
            parsedAudio.RingCurrentFrames != 720 ||
            parsedAudio.RingMinFrames != 240 || parsedAudio.RingMaxFrames != 1920 ||
            parsedAudio.JitterCurrentPackets != 4 || parsedAudio.JitterMinPackets != 0 ||
            parsedAudio.JitterMaxPackets != 8 || parsedAudio.CallbackLastUs != 180 ||
            parsedAudio.CallbackMaxUs != 320 || parsedAudio.PlayoutLastIntervalUs != 5000 ||
            parsedAudio.PlayoutMaxIntervalUs != 5200 || parsedAudio.PlayoutLastWorkUs != 300 ||
            parsedAudio.PlayoutMaxWorkUs != 420 || parsedAudio.PacketLastInterarrivalUs != 5000 ||
            parsedAudio.PacketMaxInterarrivalUs != 12000 || parsedAudio.UnderflowEventCount != 7 ||
            parsedAudio.UnderflowFrames != 456 ||
            ParseAudioDiagnosticsFeatureReport(audioReport.AsSpan(1)) is not null)
            return SelfCheckFailure("Audio playout diagnostic Feature report parsing lost fields or accepted an invalid layout.");

        var startupAudioReport = new byte[DiagnosticsFeatureReportBytes + 1];
        startupAudioReport[0] = AudioStartupDiagnosticsFeatureReportId;
        startupAudioReport[1] = 2;
        startupAudioReport[2] = 2;
        BinaryPrimitives.WriteUInt16LittleEndian(startupAudioReport.AsSpan(3), 3);
        BinaryPrimitives.WriteUInt32LittleEndian(startupAudioReport.AsSpan(5), 123456);
        BinaryPrimitives.WriteUInt32LittleEndian(startupAudioReport.AsSpan(9), 960);
        BinaryPrimitives.WriteUInt32LittleEndian(startupAudioReport.AsSpan(13), 2);
        BinaryPrimitives.WriteUInt32LittleEndian(startupAudioReport.AsSpan(17), 0);
        BinaryPrimitives.WriteUInt32LittleEndian(startupAudioReport.AsSpan(21), 0);
        BinaryPrimitives.WriteUInt32LittleEndian(startupAudioReport.AsSpan(25), 480);
        BinaryPrimitives.WriteUInt32LittleEndian(startupAudioReport.AsSpan(29), 1);
        BinaryPrimitives.WriteUInt32LittleEndian(startupAudioReport.AsSpan(33), 40442);
        BinaryPrimitives.WriteUInt32LittleEndian(startupAudioReport.AsSpan(37), 0);
        BinaryPrimitives.WriteUInt32LittleEndian(startupAudioReport.AsSpan(41), 40420);
        BinaryPrimitives.WriteUInt16LittleEndian(startupAudioReport.AsSpan(45), 960);
        BinaryPrimitives.WriteUInt16LittleEndian(startupAudioReport.AsSpan(47), 480);
        BinaryPrimitives.WriteUInt16LittleEndian(startupAudioReport.AsSpan(49), 1920);
        BinaryPrimitives.WriteUInt16LittleEndian(startupAudioReport.AsSpan(51), 5);
        var parsedStartupAudio = ParseAudioStartupDiagnosticsFeatureReport(startupAudioReport);
        if (parsedStartupAudio is null || parsedStartupAudio.Role != "sink" ||
            parsedStartupAudio.Version != 2 || parsedStartupAudio.Flags != 3 ||
            parsedStartupAudio.UptimeMs != 123456 ||
            parsedStartupAudio.PrefillWaitFrames != 960 || parsedStartupAudio.PrefillWaitEvents != 2 ||
            parsedStartupAudio.HardUnderflowFrames != 0 || parsedStartupAudio.HardUnderflowEvents != 0 ||
            parsedStartupAudio.SessionResetSilenceFrames != 480 ||
            parsedStartupAudio.SessionResetSilenceEvents != 1 ||
            parsedStartupAudio.LastPrefillUptimeMs != 40442 ||
            parsedStartupAudio.LastSessionResetSilenceUptimeMs != 40420 ||
            parsedStartupAudio.TargetFrames != 960 || parsedStartupAudio.CallbackFrames != 480 ||
            parsedStartupAudio.RingCurrentFrames != 1920 || parsedStartupAudio.JitterCurrentPackets != 5 ||
            parsedStartupAudio.StreamStartAvailableFrames != 0 ||
            parsedStartupAudio.StreamStartCorrectionPpm != 0 ||
            parsedStartupAudio.StreamPrefillTrimmedFrames != 0 ||
            ParseAudioStartupDiagnosticsFeatureReport(startupAudioReport.AsSpan(1)) is not null)
            return SelfCheckFailure("Audio startup-classification Feature report parsing lost fields or accepted an invalid layout.");
        startupAudioReport[1] = 3;
        BinaryPrimitives.WriteUInt16LittleEndian(startupAudioReport.AsSpan(49), 960);
        BinaryPrimitives.WriteInt16LittleEndian(startupAudioReport.AsSpan(51), -125);
        BinaryPrimitives.WriteUInt32LittleEndian(startupAudioReport.AsSpan(53), 1920);
        var parsedTrimAudio = ParseAudioStartupDiagnosticsFeatureReport(startupAudioReport);
        if (parsedTrimAudio is null || parsedTrimAudio.Version != 3 ||
            parsedTrimAudio.StreamStartAvailableFrames != 960 ||
            parsedTrimAudio.StreamStartCorrectionPpm != -125 ||
            parsedTrimAudio.StreamPrefillTrimmedFrames != 1920)
            return SelfCheckFailure("Audio startup Feature report v3 lost the intentional prefill-trim counter.");
        startupAudioReport[1] = 4;
        BinaryPrimitives.WriteUInt16LittleEndian(startupAudioReport.AsSpan(3), 0x48D3);
        var parsedGenerationAudio = ParseAudioStartupDiagnosticsFeatureReport(startupAudioReport);
        if (parsedGenerationAudio is null || parsedGenerationAudio.Version != 4 ||
            parsedGenerationAudio.Flags != 0x48D3 || parsedGenerationAudio.StreamStartGeneration != 0x1234 ||
            parsedGenerationAudio.StreamStartAvailableFrames != 960 ||
            parsedGenerationAudio.StreamPrefillTrimmedFrames != 1920)
            return SelfCheckFailure("Audio startup Feature report v4 lost its stream-start generation token.");

        var transportReport = new byte[UsbTransportDiagnosticsFeatureReportBytes + 1];
        transportReport[0] = UsbTransportDiagnosticsFeatureReportId;
        transportReport[1] = 1;
        transportReport[2] = 2;
        BinaryPrimitives.WriteUInt16LittleEndian(transportReport.AsSpan(3), 3);
        BinaryPrimitives.WriteUInt32LittleEndian(transportReport.AsSpan(5), 123456);
        BinaryPrimitives.WriteUInt32LittleEndian(transportReport.AsSpan(9), 99);
        BinaryPrimitives.WriteUInt32LittleEndian(transportReport.AsSpan(13), 98);
        BinaryPrimitives.WriteUInt32LittleEndian(transportReport.AsSpan(17), 97);
        BinaryPrimitives.WriteUInt32LittleEndian(transportReport.AsSpan(21), 1);
        BinaryPrimitives.WriteUInt32LittleEndian(transportReport.AsSpan(25), 96);
        BinaryPrimitives.WriteUInt32LittleEndian(transportReport.AsSpan(29), 96);
        BinaryPrimitives.WriteUInt32LittleEndian(transportReport.AsSpan(33), 64);
        BinaryPrimitives.WriteUInt32LittleEndian(transportReport.AsSpan(37), 0);
        var parsedTransport = ParseUsbTransportDiagnosticsFeatureReport(transportReport);
        var shortTransport = ParseUsbTransportDiagnosticsFeatureReport(transportReport.AsSpan(0, 56));
        transportReport[0] = AudioStartupDiagnosticsFeatureReportId;
        var wrongTransportId = ParseUsbTransportDiagnosticsFeatureReport(transportReport);
        transportReport[0] = UsbTransportDiagnosticsFeatureReportId;
        transportReport[1] = 2;
        var unsupportedTransportVersion = ParseUsbTransportDiagnosticsFeatureReport(transportReport);
        transportReport[1] = 1;
        transportReport[2] = 9;
        var invalidTransportRole = ParseUsbTransportDiagnosticsFeatureReport(transportReport);
        if (parsedTransport is null || parsedTransport.Version != 1 || parsedTransport.Role != "sink" ||
            parsedTransport.Flags != 3 || parsedTransport.UptimeMs != 123456 ||
            parsedTransport.DcdCompleteCount != 99 || parsedTransport.EventReceivedCount != 98 ||
            parsedTransport.EventQueuedCount != 97 || parsedTransport.EventQueueFailedCount != 1 ||
            parsedTransport.EventDispatchedCount != 96 || parsedTransport.AppReportCompletedCount != 96 ||
            parsedTransport.LastEventLength != 64 || parsedTransport.LastEventResult != 0 ||
            shortTransport is not null || wrongTransportId is not null ||
            unsupportedTransportVersion is not null || invalidTransportRole is not null)
            return SelfCheckFailure("USB transport Feature report ID 7 parsing lost fields or accepted malformed data.");

        var underflowTraceReport = new byte[DiagnosticsFeatureReportBytes + 1];
        underflowTraceReport[0] = UnderflowTraceFeatureReportId;
        underflowTraceReport[1] = 1;
        underflowTraceReport[2] = 2;
        underflowTraceReport[3] = 2;
        BinaryPrimitives.WriteUInt16LittleEndian(underflowTraceReport.AsSpan(5), 5);
        BinaryPrimitives.WriteUInt16LittleEndian(underflowTraceReport.AsSpan(7), 3);
        var firstTraceOffset = 9;
        BinaryPrimitives.WriteUInt32LittleEndian(underflowTraceReport.AsSpan(firstTraceOffset), 123456);
        underflowTraceReport[firstTraceOffset + 4] = 0xF0;
        underflowTraceReport[firstTraceOffset + 5] = 0x50;
        underflowTraceReport[firstTraceOffset + 6] = 0x17;
        underflowTraceReport[firstTraceOffset + 7] = 0xE0;
        underflowTraceReport[firstTraceOffset + 8] = 0x01;
        underflowTraceReport[firstTraceOffset + 9] = 0x23;
        underflowTraceReport[firstTraceOffset + 10] = 0x51;
        underflowTraceReport[firstTraceOffset + 11] = 0x34;
        BinaryPrimitives.WriteUInt16LittleEndian(underflowTraceReport.AsSpan(firstTraceOffset + 12), 0x5678);
        BinaryPrimitives.WriteInt16LittleEndian(underflowTraceReport.AsSpan(firstTraceOffset + 14), -200);
        BinaryPrimitives.WriteUInt16LittleEndian(underflowTraceReport.AsSpan(firstTraceOffset + 16), 5000);
        underflowTraceReport[firstTraceOffset + 18] = 8;
        underflowTraceReport[firstTraceOffset + 19] = 2;
        underflowTraceReport[firstTraceOffset + 20] = 0x56;
        underflowTraceReport[firstTraceOffset + 21] = 0x34;
        underflowTraceReport[firstTraceOffset + 22] = 0x12;
        underflowTraceReport[firstTraceOffset + 23] = 0;
        var secondTraceOffset = firstTraceOffset + 24;
        BinaryPrimitives.WriteUInt32LittleEndian(underflowTraceReport.AsSpan(secondTraceOffset), 123900);
        underflowTraceReport[secondTraceOffset + 4] = 0x6B;
        underflowTraceReport[secondTraceOffset + 5] = 0x50;
        underflowTraceReport[secondTraceOffset + 6] = 0x17;
        underflowTraceReport[secondTraceOffset + 7] = 0xE0;
        underflowTraceReport[secondTraceOffset + 8] = 0x01;
        underflowTraceReport[secondTraceOffset + 9] = 0x33;
        underflowTraceReport[secondTraceOffset + 10] = 0x43;
        underflowTraceReport[secondTraceOffset + 11] = 0x44;
        BinaryPrimitives.WriteUInt16LittleEndian(underflowTraceReport.AsSpan(secondTraceOffset + 12), 0x1111);
        BinaryPrimitives.WriteInt16LittleEndian(underflowTraceReport.AsSpan(secondTraceOffset + 14), 321);
        BinaryPrimitives.WriteUInt16LittleEndian(underflowTraceReport.AsSpan(secondTraceOffset + 16), 65000);
        underflowTraceReport[secondTraceOffset + 18] = 7;
        underflowTraceReport[secondTraceOffset + 19] = 1;
        underflowTraceReport[secondTraceOffset + 20] = 0x21;
        underflowTraceReport[secondTraceOffset + 21] = 0x43;
        underflowTraceReport[secondTraceOffset + 22] = 0x65;
        underflowTraceReport[secondTraceOffset + 23] = 0;
        var parsedUnderflowTrace = ParseUnderflowTraceFeatureReport(underflowTraceReport);
        var shortUnderflowTrace = ParseUnderflowTraceFeatureReport(underflowTraceReport.AsSpan(0, 56));
        underflowTraceReport[3] = 3;
        var invalidUnderflowTraceCount = ParseUnderflowTraceFeatureReport(underflowTraceReport);
        underflowTraceReport[3] = 2;
        underflowTraceReport[firstTraceOffset + 8] |= 0x10;
        var nonzeroCallbackReservedNibble = ParseUnderflowTraceFeatureReport(underflowTraceReport);
        underflowTraceReport[firstTraceOffset + 8] &= 0x0F;
        underflowTraceReport[firstTraceOffset + 19] = 3;
        var invalidPlayoutResult = ParseUnderflowTraceFeatureReport(underflowTraceReport);
        underflowTraceReport[firstTraceOffset + 19] = 2;
        underflowTraceReport[1] = 2;
        var unsupportedUnderflowTraceVersion = ParseUnderflowTraceFeatureReport(underflowTraceReport);
        if (parsedUnderflowTrace is null || parsedUnderflowTrace.Version != 1 ||
            parsedUnderflowTrace.Role != "sink" || parsedUnderflowTrace.TotalEventsLow16 != 5 ||
            parsedUnderflowTrace.OverwrittenEventsLow16 != 3 || parsedUnderflowTrace.Events.Count != 2 ||
            parsedUnderflowTrace.Events[0].UptimeMs != 123456 ||
            parsedUnderflowTrace.Events[0].MissingFrames != 240 ||
            parsedUnderflowTrace.Events[0].AvailableFrames != 373 ||
            parsedUnderflowTrace.Events[0].CallbackFrames != 480 ||
            parsedUnderflowTrace.Events[0].RingReadIndex != 0x123 ||
            parsedUnderflowTrace.Events[0].RingWriteIndex != 0x345 ||
            parsedUnderflowTrace.Events[0].AsrcPhaseQ16 != 0x5678 ||
            parsedUnderflowTrace.Events[0].AsrcCorrectionPpm != -200 ||
            parsedUnderflowTrace.Events[0].PacketAgeUs != 5000 ||
            parsedUnderflowTrace.Events[0].JitterQueued != 8 ||
            parsedUnderflowTrace.Events[0].LastPlayoutResult != 2 ||
            parsedUnderflowTrace.Events[0].ExpectedSequenceLow24 != 0x123456 ||
            parsedUnderflowTrace.Events[1].UptimeMs != 123900 ||
            parsedUnderflowTrace.Events[1].MissingFrames != 107 ||
            parsedUnderflowTrace.Events[1].PacketAgeUs != 65000 ||
            parsedUnderflowTrace.Events[1].RingReadIndex != 0x333 ||
            parsedUnderflowTrace.Events[1].RingWriteIndex != 0x444 ||
            parsedUnderflowTrace.Events[1].LastPlayoutResult != 1 ||
            parsedUnderflowTrace.Events[1].ExpectedSequenceLow24 != 0x654321 ||
            shortUnderflowTrace is not null || invalidUnderflowTraceCount is not null ||
            unsupportedUnderflowTraceVersion is not null ||
            nonzeroCallbackReservedNibble is not null || invalidPlayoutResult is not null)
            return SelfCheckFailure("Underflow trace Feature report ID 8 parsing lost fields or accepted malformed data.");
        underflowTraceReport[0] = UsbTransportDiagnosticsFeatureReportId;
        if (ParseUnderflowTraceFeatureReport(underflowTraceReport) is not null)
            return SelfCheckFailure("Underflow trace parser accepted another Feature report ID.");
        var emptyUnderflowTrace = new UnderflowTraceSample(1, "sink", 0, 0,
            Array.Empty<UnderflowTraceEvent>());
        if (GetUnderflowTraceReadOutcome(true, 2, 0, 0) != "REPORT-READ-PASS" ||
            HasUnderflowTraceEvents(emptyUnderflowTrace) ||
            !HasUnderflowTraceEvents(parsedUnderflowTrace) ||
            GetUnderflowTraceReadOutcome(true, 2, 1, 0) != "REPORT-READ-FAIL" ||
            GetUnderflowTraceReadOutcome(false, 2, 0, 0) != "NOT-RUN")
            return SelfCheckFailure("Underflow trace read status did not distinguish report access from observed events.");
        var pseudonymSalt = Enumerable.Range(0, 32).Select(value => (byte)value).ToArray();
        var apPseudonym = FormatIdentifierPseudonym(parsedWifi.ApBssidHash32, pseudonymSalt);
        var stationPseudonym = FormatIdentifierPseudonym(parsedWifi.StationMacHash32, pseudonymSalt);
        var changedSalt = pseudonymSalt.Select(value => (byte)(value ^ 0xA5)).ToArray();
        if (apPseudonym.Length != 16 || stationPseudonym.Length != 16 || apPseudonym == stationPseudonym ||
            stationPseudonym != FormatIdentifierPseudonym(parsedWifi.StationMacHash32, pseudonymSalt) ||
            stationPseudonym == FormatIdentifierPseudonym(parsedWifi.StationMacHash32, changedSalt))
            return SelfCheckFailure("Wi-Fi hardware identifiers were not pseudonymized consistently within a trial salt.");
        if (CombineFeatureProbeOutcomes("PASS", "FAIL") != "FAIL" ||
            CombineFeatureProbeOutcomes("PASS", "INCONCLUSIVE") != "INCONCLUSIVE" ||
            CombineFeatureProbeOutcomes("PASS", "PASS") != "PASS")
            return SelfCheckFailure("A failed or unavailable Wi-Fi Feature probe did not affect the overall diagnostic outcome.");
        if (GetOptionalUsbTransportDiagnosticsOutcome(false, 0, 0, 0) != "NOT-RUN" ||
            GetOptionalUsbTransportDiagnosticsOutcome(true, 0, 0, 0) != "NOT-SUPPORTED" ||
            GetOptionalUsbTransportDiagnosticsOutcome(true, 0, 1, 0) != "INCONCLUSIVE" ||
            GetOptionalUsbTransportDiagnosticsOutcome(true, 1, 0, 0) != "INCONCLUSIVE" ||
            GetOptionalUsbTransportDiagnosticsOutcome(true, 2, 0, 1) != "FAIL" ||
            GetOptionalUsbTransportDiagnosticsOutcome(true, 2, 0, 0) != "PASS")
            return SelfCheckFailure("Optional USB transport Feature report availability or malformed-data verdicts are incorrect.");
        if (GetUsbTransportCounterDelta(uint.MaxValue - 2, 3) != 6 ||
            GetUsbTransportCounterDelta(99, 99) != 0)
            return SelfCheckFailure("USB transport stage-counter wraparound accounting is incorrect.");

        if (CountDiagnosticsFeatureCandidates(new[] { 0, 1, 56 }) != 0 ||
            CountDiagnosticsFeatureCandidates(new[] { 0, 57 }) != 1 ||
            CountDiagnosticsFeatureCandidates(new[] { 57, 64 }) != 2)
            return SelfCheckFailure("Diagnostic feature-capability selection accepted a non-unique or undersized interface.");
        if (GetPnpInstanceId(@"\\?\HID#VID_303A&PID_82D0&MI_03&Col01#7&TEST&0&0000#{4D1E55B2-F16F-11CF-88CB-001111000030}") !=
                @"HID\VID_303A&PID_82D0&MI_03&Col01\7&TEST&0&0000" ||
            GetPnpInstanceId(@"\\?\USB#VID_303A&PID_82D0#7&TEST#{4D1E55B2-F16F-11CF-88CB-001111000030}") is not null)
            return SelfCheckFailure("HID interface-path to PnP instance matching accepted an invalid path.");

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
            wifiDiagnosticsFeatureFieldsChecked = true,
            wifiIdentifierPseudonymizationChecked = true,
            wifiFeatureReport4CapabilityChecked = true,
            audioDiagnosticsFeatureFieldsChecked = true,
            audioStartupClassificationFeatureFieldsChecked = true,
            audioStartupTrimV3FieldsChecked = true,
            usbTransportDiagnosticsFeatureFieldsChecked = true,
            underflowTraceFeatureFieldsChecked = true,
            underflowTraceReadOutcomeClassificationChecked = true,
            usbTransportDiagnosticsOutcomeClassificationChecked = true,
            usbTransportDiagnosticsCounterWraparoundChecked = true,
            wifiFeatureOutcomeGatingChecked = true,
            featureCapabilitySelectionChecked = true,
            pnpInstanceMatchingChecked = true,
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
            var productName = device.GetProductName();
            var featureReportLength = device.GetMaxFeatureReportLength();
            var expectedRole = ExpectedRoleFromProduct(productName);
            var wifiProbe = expectedRole is null
                ? new WifiFeatureProbeResult(null, "UnknownProductRole", null)
                : ProbeWifiFeatureReport(device, featureReportLength, expectedRole);
            Console.WriteLine(JsonSerializer.Serialize(new
            {
                product = productName,
                manufacturer = device.GetManufacturer(),
                inputReportLength = device.GetMaxInputReportLength(),
                outputReportLength = device.GetMaxOutputReportLength(),
                featureReportLength,
                wifiFeatureReport4Supported = wifiProbe.Sample is not null,
                wifiFeatureRole = wifiProbe.Sample?.Role,
                wifiFeatureProbeErrorType = wifiProbe.ErrorType,
                wifiFeatureProbeHResult = wifiProbe.ErrorHResult is null
                    ? null : $"0x{wifiProbe.ErrorHResult.Value:X8}",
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
        string outputPath, string? pnpInstanceId = null, string? pseudonymSaltHex = null,
        bool includeAudioDiagnostics = false, bool includeUsbTransportDiagnostics = false,
        bool includeUnderflowTrace = false)
    {
        if (string.IsNullOrWhiteSpace(productContains) || seconds is < 1 or > 3600 ||
            intervalMilliseconds is < 100 or > 60000) return 2;

        byte[] pseudonymSalt;
        try
        {
            pseudonymSalt = string.IsNullOrWhiteSpace(pseudonymSaltHex)
                ? RandomNumberGenerator.GetBytes(32)
                : Convert.FromHexString(pseudonymSaltHex);
            if (pseudonymSalt.Length != 32)
            {
                Console.Error.WriteLine("Wi-Fi pseudonym salt must be exactly 64 hexadecimal characters.");
                return 2;
            }
        }
        catch (FormatException)
        {
            Console.Error.WriteLine("Wi-Fi pseudonym salt must be exactly 64 hexadecimal characters.");
            return 2;
        }

        var roleMatches = DeviceList.Local.GetHidDevices(VendorId, ProductId)
            .Where(d => (d.GetProductName() ?? "").Contains(productContains, StringComparison.OrdinalIgnoreCase))
            .ToArray();
        var expectedRole = ExpectedRoleFromProduct(productContains);
        if (expectedRole is null)
        {
            Console.Error.WriteLine("Wi-Fi Feature probing requires a Source or Sink product role.");
            return 2;
        }
        var descriptorCandidates = roleMatches
            .Select((device, index) => new
            {
                Device = device,
                Index = index,
                FeatureReportLength = device.GetMaxFeatureReportLength(),
                PnpInstanceId = GetPnpInstanceId(device.DevicePath),
            })
            .Where(candidate => SupportsDiagnosticsFeatureReport(candidate.FeatureReportLength) &&
                (pnpInstanceId is null || string.Equals(candidate.PnpInstanceId, pnpInstanceId,
                    StringComparison.OrdinalIgnoreCase)))
            .ToArray();
        var capabilityProbes = descriptorCandidates
            .Select(candidate => new
            {
                candidate.Device,
                candidate.Index,
                candidate.FeatureReportLength,
                candidate.PnpInstanceId,
                WifiProbe = ProbeWifiFeatureReport(candidate.Device, candidate.FeatureReportLength, expectedRole),
            })
            .ToArray();
        var candidates = capabilityProbes.Where(candidate => candidate.WifiProbe.Sample is not null).ToArray();
        if (candidates.Length != 1)
        {
            Console.Error.WriteLine(JsonSerializer.Serialize(new
            {
                outcome = "NOT-RUN",
                reason = candidates.Length == 0
                    ? "No requested role interface returned a valid Wi-Fi diagnostics Feature report ID 4."
                    : "More than one requested role interface returned a valid Wi-Fi diagnostics Feature report ID 4.",
                productContains,
                matchingInterfaceCount = roleMatches.Length,
                featureCandidateCount = candidates.Length,
                descriptorCandidateCount = descriptorCandidates.Length,
                report4ProbeResults = capabilityProbes.Select(candidate => new
                {
                    index = candidate.Index,
                    featureReportLength = candidate.FeatureReportLength,
                    supported = candidate.WifiProbe.Sample is not null,
                    errorType = candidate.WifiProbe.ErrorType,
                    errorHResult = candidate.WifiProbe.ErrorHResult is null
                        ? null : $"0x{candidate.WifiProbe.ErrorHResult.Value:X8}",
                }),
                pnpInstanceIdSupplied = pnpInstanceId is not null,
                pnpInstanceIdOmitted = true,
                interfaces = roleMatches.Select((device, index) => new
                {
                    index,
                    product = device.GetProductName(),
                    featureReportLength = device.GetMaxFeatureReportLength(),
                    pathOmitted = true,
                }),
            }));
            return 3;
        }

        var selected = candidates[0];
        var device = selected.Device;
        if (!device.TryOpen(out var stream))
        {
            Console.Error.WriteLine(JsonSerializer.Serialize(new
            {
                outcome = "NOT-RUN",
                reason = "The selected HID feature interface could not be opened.",
                product = device.GetProductName(),
                selectedInterfaceIndex = selected.Index,
                featureReportLength = selected.FeatureReportLength,
            }));
            return 3;
        }

        var fullPath = Path.GetFullPath(outputPath);
        Directory.CreateDirectory(Path.GetDirectoryName(fullPath)!);
        using (stream)
        using (var writer = new StreamWriter(new FileStream(fullPath, FileMode.Create,
                   FileAccess.Write, FileShare.Read)))
        {
            var reportBuffer = new byte[Math.Max(DiagnosticsFeatureReportWireBytes,
                selected.FeatureReportLength)];
            var startedUtc = DateTimeOffset.UtcNow;
            var watch = Stopwatch.StartNew();
            var reportCount = 0;
            var readErrors = 0;
            var malformedReports = 0;
            var wifiReportCount = 0;
            var wifiReadErrors = 0;
            var wifiMalformedReports = 0;
            var audioReportCount = 0;
            var audioReadErrors = 0;
            var audioMalformedReports = 0;
            var audioStartupReportCount = 0;
            var audioStartupReadErrors = 0;
            var audioStartupMalformedReports = 0;
            var usbTransportReportCount = 0;
            var usbTransportReadErrors = 0;
            var usbTransportMalformedReports = 0;
            var underflowTraceReportCount = 0;
            var underflowTraceReadErrors = 0;
            var underflowTraceMalformedReports = 0;
            var underflowTraceEventsObserved = false;
            FeatureProbeSample? firstSample = null;
            FeatureProbeSample? lastSample = null;
            WifiProbeSample? firstWifiSample = null;
            WifiProbeSample? lastWifiSample = null;
            AudioDiagnosticsSample? firstAudioSample = null;
            AudioDiagnosticsSample? lastAudioSample = null;
            ObservedAudioStartupDiagnosticsSample? firstAudioStartupSample = null;
            ObservedAudioStartupDiagnosticsSample? lastAudioStartupSample = null;
            UsbTransportDiagnosticsSample? firstUsbTransportSample = null;
            UsbTransportDiagnosticsSample? lastUsbTransportSample = null;
            UnderflowTraceSample? lastUnderflowTraceSample = null;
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
                        hResult = $"0x{exception.HResult:X8}",
                    }));
                }

                Array.Clear(reportBuffer);
                reportBuffer[0] = WifiDiagnosticsFeatureReportId;
                try
                {
                    stream.GetFeature(reportBuffer);
                    var wifiSample = ParseWifiFeatureReport(reportBuffer);
                    if (wifiSample is null)
                    {
                        wifiMalformedReports++;
                        writer.WriteLine(JsonSerializer.Serialize(new
                        {
                            eventType = "wifi_feature_malformed",
                            observedUtc = DateTimeOffset.UtcNow,
                            elapsedSeconds = watch.Elapsed.TotalSeconds,
                            reportId = WifiDiagnosticsFeatureReportId,
                        }));
                    }
                    else
                    {
                        wifiReportCount++;
                        firstWifiSample ??= wifiSample;
                        lastWifiSample = wifiSample;
                        writer.WriteLine(JsonSerializer.Serialize(new
                        {
                            eventType = "wifi_state",
                            observedUtc = DateTimeOffset.UtcNow,
                            elapsedSeconds = watch.Elapsed.TotalSeconds,
                            reportId = WifiDiagnosticsFeatureReportId,
                            reportVersion = 1,
                            role = wifiSample.Role,
                            mode = wifiSample.Mode,
                            channel = wifiSample.Channel,
                            flags = wifiSample.Flags,
                            linkUp = (wifiSample.Flags & 1) != 0,
                            localIpValid = (wifiSample.Flags & 2) != 0,
                            socketReady = (wifiSample.Flags & 4) != 0,
                            bssidHashValid = (wifiSample.Flags & 8) != 0,
                            stationHashValid = (wifiSample.Flags & 16) != 0,
                            peerIpv4Valid = (wifiSample.Flags & 32) != 0,
                            apClientCount = wifiSample.ApClientCount,
                            localIpv4 = (wifiSample.Flags & 2) != 0
                                ? FormatIpv4(wifiSample.LocalIpv4) : null,
                            localUdpPort = wifiSample.LocalUdpPort,
                            peerIpv4 = (wifiSample.Flags & 32) != 0
                                ? FormatIpv4(wifiSample.PeerIpv4) : null,
                            peerUdpPort = wifiSample.PeerUdpPort,
                            apBssidPseudonym = (wifiSample.Flags & 8) != 0
                                ? FormatIdentifierPseudonym(wifiSample.ApBssidHash32, pseudonymSalt) : null,
                            stationMacPseudonym = (wifiSample.Flags & 16) != 0
                                ? FormatIdentifierPseudonym(wifiSample.StationMacHash32, pseudonymSalt) : null,
                            lastUdpEventUptimeMs = wifiSample.LastUdpEventMs,
                            udpWorkerHeartbeatUptimeMs = wifiSample.UdpWorkerHeartbeatMs,
                            wifiJoinEvents = wifiSample.WifiJoinEvents,
                            wifiLeaveEvents = wifiSample.WifiLeaveEvents,
                            socketErrors = wifiSample.SocketErrors,
                            lastSocketErrno = wifiSample.LastSocketErrno,
                            rssiDbm = wifiSample.RssiDbm,
                            samplePeriodMs = wifiSample.SamplePeriodMs,
                            rawHardwareAddressesAndStableHashesOmitted = true,
                            identifierPseudonymization = "HMAC-SHA256 truncated to 64 bits; trial scoped; salt omitted",
                        }));
                    }
                }
                catch (Exception exception)
                {
                    wifiReadErrors++;
                    writer.WriteLine(JsonSerializer.Serialize(new
                    {
                        eventType = "wifi_feature_read_error",
                        observedUtc = DateTimeOffset.UtcNow,
                        elapsedSeconds = watch.Elapsed.TotalSeconds,
                        exceptionType = exception.GetType().Name,
                        hResult = $"0x{exception.HResult:X8}",
                    }));
                }

                if (includeAudioDiagnostics)
                {
                    Array.Clear(reportBuffer);
                    reportBuffer[0] = AudioDiagnosticsFeatureReportId;
                    try
                    {
                        stream.GetFeature(reportBuffer);
                        var audioSample = ParseAudioDiagnosticsFeatureReport(reportBuffer);
                        if (audioSample is null || audioSample.Role != expectedRole)
                        {
                            audioMalformedReports++;
                            writer.WriteLine(JsonSerializer.Serialize(new
                            {
                                eventType = "audio_diagnostics_malformed",
                                observedUtc = DateTimeOffset.UtcNow,
                                elapsedSeconds = watch.Elapsed.TotalSeconds,
                                reportId = AudioDiagnosticsFeatureReportId,
                            }));
                        }
                        else
                        {
                            audioReportCount++;
                            firstAudioSample ??= audioSample;
                            lastAudioSample = audioSample;
                            writer.WriteLine(JsonSerializer.Serialize(new
                            {
                                eventType = "audio_diagnostics_state",
                                observedUtc = DateTimeOffset.UtcNow,
                                elapsedSeconds = watch.Elapsed.TotalSeconds,
                                reportId = AudioDiagnosticsFeatureReportId,
                                reportVersion = 1,
                                role = audioSample.Role,
                                flags = audioSample.Flags,
                                streamActive = (audioSample.Flags & 1) != 0,
                                asrcPrimed = (audioSample.Flags & 2) != 0,
                                uptimeMs = audioSample.UptimeMs,
                                lastUnderflowUptimeMs = audioSample.LastUnderflowUptimeMs,
                                lastUnderflowAvailableFrames = audioSample.LastUnderflowAvailableFrames,
                                lastUnderflowCallbackFrames = audioSample.LastUnderflowCallbackFrames,
                                lastUnderflowMissingFrames = audioSample.LastUnderflowMissingFrames,
                                lastUnderflowReason = audioSample.LastUnderflowReason switch
                                {
                                    1 => "ring-underflow",
                                    2 => "session-reset-silence",
                                    3 => "asrc-prefill-wait",
                                    _ => "none-or-unknown",
                                },
                                ringCurrentFrames = audioSample.RingCurrentFrames,
                                ringMinFrames = audioSample.RingMinFrames,
                                ringMaxFrames = audioSample.RingMaxFrames,
                                jitterCurrentPackets = audioSample.JitterCurrentPackets,
                                jitterMinPackets = audioSample.JitterMinPackets,
                                jitterMaxPackets = audioSample.JitterMaxPackets,
                                callbackLastUs = audioSample.CallbackLastUs,
                                callbackMaxUs = audioSample.CallbackMaxUs,
                                playoutLastIntervalUs = audioSample.PlayoutLastIntervalUs,
                                playoutMaxIntervalUs = audioSample.PlayoutMaxIntervalUs,
                                playoutLastWorkUs = audioSample.PlayoutLastWorkUs,
                                playoutMaxWorkUs = audioSample.PlayoutMaxWorkUs,
                                packetLastInterarrivalUs = audioSample.PacketLastInterarrivalUs,
                                packetMaxInterarrivalUs = audioSample.PacketMaxInterarrivalUs,
                                underflowEventCount = audioSample.UnderflowEventCount,
                                underflowFrames = audioSample.UnderflowFrames,
                            }));
                        }
                    }
                    catch (Exception exception)
                    {
                        audioReadErrors++;
                        writer.WriteLine(JsonSerializer.Serialize(new
                        {
                            eventType = "audio_diagnostics_read_error",
                            observedUtc = DateTimeOffset.UtcNow,
                            elapsedSeconds = watch.Elapsed.TotalSeconds,
                            exceptionType = exception.GetType().Name,
                            hResult = $"0x{exception.HResult:X8}",
                        }));
                    }
                }

                if (includeAudioDiagnostics)
                {
                    Array.Clear(reportBuffer);
                    reportBuffer[0] = AudioStartupDiagnosticsFeatureReportId;
                    var startupSampleUtc = DateTimeOffset.UtcNow;
                    var startupSampleElapsed = watch.Elapsed.TotalSeconds;
                    try
                    {
                        stream.GetFeature(reportBuffer);
                        var startupSample = ParseAudioStartupDiagnosticsFeatureReport(reportBuffer);
                        if (startupSample is null || startupSample.Role != expectedRole)
                        {
                            audioStartupMalformedReports++;
                            writer.WriteLine(JsonSerializer.Serialize(new
                            {
                                eventType = "audio_startup_diagnostics_malformed",
                                observedUtc = startupSampleUtc,
                                elapsedSeconds = startupSampleElapsed,
                                reportId = AudioStartupDiagnosticsFeatureReportId,
                            }));
                        }
                        else
                        {
                            audioStartupReportCount++;
                            var observed = new ObservedAudioStartupDiagnosticsSample(
                                startupSampleUtc, startupSampleElapsed, startupSample);
                            firstAudioStartupSample ??= observed;
                            lastAudioStartupSample = observed;
                            writer.WriteLine(JsonSerializer.Serialize(new
                            {
                                eventType = "audio_startup_diagnostics_state",
                                observedUtc = startupSampleUtc,
                                elapsedSeconds = startupSampleElapsed,
                                reportId = AudioStartupDiagnosticsFeatureReportId,
                                reportVersion = startupSample.Version,
                                role = startupSample.Role,
                                flags = startupSample.Flags,
                                streamActive = (startupSample.Flags & 1) != 0,
                                asrcPrimed = (startupSample.Flags & 2) != 0,
                                uptimeMs = startupSample.UptimeMs,
                                prefillWaitFrames = startupSample.PrefillWaitFrames,
                                prefillWaitEvents = startupSample.PrefillWaitEvents,
                                hardUnderflowFrames = startupSample.HardUnderflowFrames,
                                hardUnderflowEvents = startupSample.HardUnderflowEvents,
                                sessionResetSilenceFrames = startupSample.SessionResetSilenceFrames,
                                sessionResetSilenceEvents = startupSample.SessionResetSilenceEvents,
                                lastPrefillUptimeMs = startupSample.LastPrefillUptimeMs,
                                lastHardUnderflowUptimeMs = startupSample.LastHardUnderflowUptimeMs,
                                lastSessionResetSilenceUptimeMs = startupSample.LastSessionResetSilenceUptimeMs,
                                targetFrames = startupSample.TargetFrames,
                                callbackFrames = startupSample.CallbackFrames,
                                ringCurrentFrames = startupSample.Version < 3
                                    ? startupSample.RingCurrentFrames : (ushort?)null,
                                jitterCurrentPackets = startupSample.Version < 3
                                    ? startupSample.JitterCurrentPackets : (ushort?)null,
                                streamStartAvailableFrames = startupSample.Version >= 3
                                    ? startupSample.StreamStartAvailableFrames : (ushort?)null,
                                streamStartCorrectionPpm = startupSample.Version >= 3
                                    ? startupSample.StreamStartCorrectionPpm : (short?)null,
                                streamPrefillTrimmedFrames = startupSample.StreamPrefillTrimmedFrames,
                                streamStartGeneration = startupSample.StreamStartGeneration,
                            }));
                        }
                    }
                    catch (Exception exception)
                    {
                        audioStartupReadErrors++;
                        writer.WriteLine(JsonSerializer.Serialize(new
                        {
                            eventType = "audio_startup_diagnostics_read_error",
                            observedUtc = startupSampleUtc,
                            elapsedSeconds = startupSampleElapsed,
                            exceptionType = exception.GetType().Name,
                            hResult = $"0x{exception.HResult:X8}",
                        }));
                    }
                }

                if (includeUsbTransportDiagnostics)
                {
                    Array.Clear(reportBuffer);
                    reportBuffer[0] = UsbTransportDiagnosticsFeatureReportId;
                    var transportSampleUtc = DateTimeOffset.UtcNow;
                    var transportSampleElapsed = watch.Elapsed.TotalSeconds;
                    try
                    {
                        stream.GetFeature(reportBuffer);
                        var transportSample = ParseUsbTransportDiagnosticsFeatureReport(reportBuffer);
                        if (transportSample is null || transportSample.Role != expectedRole)
                        {
                            usbTransportMalformedReports++;
                            writer.WriteLine(JsonSerializer.Serialize(new
                            {
                                eventType = "usb_transport_diagnostics_malformed",
                                observedUtc = transportSampleUtc,
                                elapsedSeconds = transportSampleElapsed,
                                reportId = UsbTransportDiagnosticsFeatureReportId,
                            }));
                        }
                        else
                        {
                            usbTransportReportCount++;
                            firstUsbTransportSample ??= transportSample;
                            lastUsbTransportSample = transportSample;
                            writer.WriteLine(JsonSerializer.Serialize(new
                            {
                                eventType = "usb_transport_diagnostics_state",
                                observedUtc = transportSampleUtc,
                                elapsedSeconds = transportSampleElapsed,
                                reportId = UsbTransportDiagnosticsFeatureReportId,
                                reportVersion = transportSample.Version,
                                role = transportSample.Role,
                                flags = transportSample.Flags,
                                mounted = (transportSample.Flags & 1) != 0,
                                hidReady = (transportSample.Flags & 2) != 0,
                                uptimeMs = transportSample.UptimeMs,
                                dcdCompleteCount = transportSample.DcdCompleteCount,
                                eventReceivedCount = transportSample.EventReceivedCount,
                                eventQueuedCount = transportSample.EventQueuedCount,
                                eventQueueFailedCount = transportSample.EventQueueFailedCount,
                                eventDispatchedCount = transportSample.EventDispatchedCount,
                                appReportCompletedCount = transportSample.AppReportCompletedCount,
                                lastEventLength = transportSample.LastEventLength,
                                lastEventResult = transportSample.LastEventResult,
                                counterSemantics = "Cumulative since MCU boot; 32-bit wrap possible. EP0 GET_FEATURE samples are not evidence of interrupt-IN host polling or USB ACK delivery.",
                            }));
                        }
                    }
                    catch (Exception exception)
                    {
                        usbTransportReadErrors++;
                        writer.WriteLine(JsonSerializer.Serialize(new
                        {
                            eventType = "usb_transport_diagnostics_read_error",
                            observedUtc = transportSampleUtc,
                            elapsedSeconds = transportSampleElapsed,
                            exceptionType = exception.GetType().Name,
                            hResult = $"0x{exception.HResult:X8}",
                        }));
                    }
                }
                if (includeUnderflowTrace)
                {
                    Array.Clear(reportBuffer);
                    reportBuffer[0] = UnderflowTraceFeatureReportId;
                    var traceSampleUtc = DateTimeOffset.UtcNow;
                    var traceSampleElapsed = watch.Elapsed.TotalSeconds;
                    try
                    {
                        stream.GetFeature(reportBuffer);
                        var traceSample = ParseUnderflowTraceFeatureReport(reportBuffer);
                        if (traceSample is null || traceSample.Role != expectedRole)
                        {
                            underflowTraceMalformedReports++;
                            writer.WriteLine(JsonSerializer.Serialize(new
                            {
                                eventType = "underflow_trace_malformed",
                                observedUtc = traceSampleUtc,
                                elapsedSeconds = traceSampleElapsed,
                                reportId = UnderflowTraceFeatureReportId,
                            }));
                        }
                        else
                        {
                            underflowTraceReportCount++;
                            lastUnderflowTraceSample = traceSample;
                            underflowTraceEventsObserved |= HasUnderflowTraceEvents(traceSample);
                            writer.WriteLine(JsonSerializer.Serialize(new
                            {
                                eventType = "underflow_trace_state",
                                observedUtc = traceSampleUtc,
                                elapsedSeconds = traceSampleElapsed,
                                reportId = UnderflowTraceFeatureReportId,
                                reportVersion = traceSample.Version,
                                role = traceSample.Role,
                                totalEventsLow16 = traceSample.TotalEventsLow16,
                                overwrittenEventsLow16 = traceSample.OverwrittenEventsLow16,
                                recordCount = traceSample.Events.Count,
                                events = traceSample.Events,
                                counterSemantics = "Two newest hard ring-underflow events; event-count fields wrap at 16 bits, ring indices and expected sequence are low bits, and age since the last jitter-accepted UDP audio packet saturates at 65535 microseconds. This EP0 snapshot is diagnostic state, not a USB audio-delivery measurement.",
                            }));
                        }
                    }
                    catch (Exception exception)
                    {
                        underflowTraceReadErrors++;
                        writer.WriteLine(JsonSerializer.Serialize(new
                        {
                            eventType = "underflow_trace_read_error",
                            observedUtc = traceSampleUtc,
                            elapsedSeconds = traceSampleElapsed,
                            exceptionType = exception.GetType().Name,
                            hResult = $"0x{exception.HResult:X8}",
                        }));
                    }
                }
                writer.Flush();
                var delay = intervalMilliseconds - (int)Math.Min(intervalMilliseconds,
                    (watch.Elapsed - sampleStarted).TotalMilliseconds);
                if (delay > 0) Thread.Sleep(delay);
            }
            watch.Stop();
            var controlReadOutcome = readErrors != 0 || malformedReports != 0
                ? "FAIL" : reportCount < 2 ? "INCONCLUSIVE" : "PASS";
            var wifiProbeOutcome = wifiReadErrors != 0 || wifiMalformedReports != 0
                ? "FAIL" : wifiReportCount < 2 ? "INCONCLUSIVE" : "PASS";
            var audioDiagnosticsOutcome = !includeAudioDiagnostics ? "NOT-RUN" :
                audioReportCount >= 2 && audioReadErrors == 0 && audioMalformedReports == 0
                    ? "PASS" : audioReportCount == 0 ? "NOT-SUPPORTED" : "FAIL";
            var audioStartupDiagnosticsOutcome = !includeAudioDiagnostics ? "NOT-RUN" :
                audioStartupReportCount >= 2 && audioStartupReadErrors == 0 &&
                    audioStartupMalformedReports == 0
                    ? "PASS" : audioStartupReportCount == 0 ? "NOT-SUPPORTED" : "FAIL";
            var usbTransportDiagnosticsOutcome = GetOptionalUsbTransportDiagnosticsOutcome(
                includeUsbTransportDiagnostics, usbTransportReportCount,
                usbTransportReadErrors, usbTransportMalformedReports);
            var underflowTraceReadOutcome = GetUnderflowTraceReadOutcome(includeUnderflowTrace,
                underflowTraceReportCount, underflowTraceReadErrors, underflowTraceMalformedReports);
            var overallOutcome = CombineFeatureProbeOutcomes(controlReadOutcome, wifiProbeOutcome);
            uint CounterDelta(Func<FeatureProbeSample, uint> select) =>
                firstSample is null || lastSample is null
                    ? 0 : unchecked(select(lastSample) - select(firstSample));
            var statusTaskCycleDelta = CounterDelta(sample => sample.StatusTaskCycles);
            var acceptedDelta = CounterDelta(sample => sample.ReportAccepted);
            var completedDelta = CounterDelta(sample => sample.ReportCompleted);
            uint WifiCounterDelta(Func<WifiProbeSample, uint> select) =>
                firstWifiSample is null || lastWifiSample is null
                    ? 0 : unchecked(select(lastWifiSample) - select(firstWifiSample));
            var summary = new
            {
                schema = "widac-hid-feature-probe-v1",
                outcome = overallOutcome,
                statusFeatureOutcome = controlReadOutcome,
                outcomeScope = "EP0 HID GET_FEATURE control requests only; not interrupt-IN delivery or audio continuity.",
                product = device.GetProductName(),
                matchingInterfaceCount = roleMatches.Length,
                selectedInterfaceIndex = selected.Index,
                featureReportLength = selected.FeatureReportLength,
                selectionPolicy = pnpInstanceId is null
                    ? "unique_diagnostic_feature_capability"
                    : "pnp_instance_id_and_diagnostic_feature_capability",
                pnpInstanceIdSupplied = pnpInstanceId is not null,
                pnpInstanceIdOmitted = true,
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
                wifiProbeOutcome,
                wifiFeatureReportId = WifiDiagnosticsFeatureReportId,
                wifiReportCount,
                wifiReadErrors,
                wifiMalformedReports,
                wifiJoinEventDelta = WifiCounterDelta(sample => sample.WifiJoinEvents),
                wifiLeaveEventDelta = WifiCounterDelta(sample => sample.WifiLeaveEvents),
                wifiSocketErrorDelta = WifiCounterDelta(sample => sample.SocketErrors),
                audioDiagnosticsRequested = includeAudioDiagnostics,
                audioDiagnosticsOutcome,
                audioDiagnosticsReportId = includeAudioDiagnostics
                    ? AudioDiagnosticsFeatureReportId : (byte?)null,
                audioDiagnosticsReportCount = audioReportCount,
                audioDiagnosticsReadErrors = audioReadErrors,
                audioDiagnosticsMalformedReports = audioMalformedReports,
                audioDiagnosticsLastSample = lastAudioSample,
                audioStartupDiagnosticsRequested = includeAudioDiagnostics,
                audioStartupDiagnosticsOutcome,
                audioStartupDiagnosticsReportId = includeAudioDiagnostics
                    ? AudioStartupDiagnosticsFeatureReportId : (byte?)null,
                audioStartupDiagnosticsReportCount = audioStartupReportCount,
                audioStartupDiagnosticsReadErrors = audioStartupReadErrors,
                audioStartupDiagnosticsMalformedReports = audioStartupMalformedReports,
                audioStartupDiagnosticsFirstSample = firstAudioStartupSample,
                audioStartupDiagnosticsLastSample = lastAudioStartupSample,
                usbTransportDiagnosticsRequested = includeUsbTransportDiagnostics,
                usbTransportDiagnosticsOutcome,
                usbTransportDiagnosticsReportId = includeUsbTransportDiagnostics
                    ? UsbTransportDiagnosticsFeatureReportId : (byte?)null,
                usbTransportDiagnosticsReportCount = usbTransportReportCount,
                usbTransportDiagnosticsReadErrors = usbTransportReadErrors,
                usbTransportDiagnosticsMalformedReports = usbTransportMalformedReports,
                usbTransportDiagnosticsFirstSample = firstUsbTransportSample,
                usbTransportDiagnosticsLastSample = lastUsbTransportSample,
                underflowTraceRequested = includeUnderflowTrace,
                underflowTraceOutcome = underflowTraceReadOutcome,
                underflowTraceReadOutcome,
                underflowTraceEventsObserved = includeUnderflowTrace
                    ? (bool?)underflowTraceEventsObserved : null,
                underflowTraceReportId = includeUnderflowTrace
                    ? UnderflowTraceFeatureReportId : (byte?)null,
                underflowTraceReportCount,
                underflowTraceReadErrors,
                underflowTraceMalformedReports,
                underflowTraceLastSample = lastUnderflowTraceSample,
            usbTransportDiagnosticsCounterDeltas = firstUsbTransportSample is null || lastUsbTransportSample is null
                ? null : new
                {
                    dcdComplete = GetUsbTransportCounterDelta(
                        firstUsbTransportSample.DcdCompleteCount, lastUsbTransportSample.DcdCompleteCount),
                    eventReceived = GetUsbTransportCounterDelta(
                        firstUsbTransportSample.EventReceivedCount, lastUsbTransportSample.EventReceivedCount),
                    eventQueued = GetUsbTransportCounterDelta(
                        firstUsbTransportSample.EventQueuedCount, lastUsbTransportSample.EventQueuedCount),
                    eventQueueFailed = GetUsbTransportCounterDelta(
                        firstUsbTransportSample.EventQueueFailedCount, lastUsbTransportSample.EventQueueFailedCount),
                    eventDispatched = GetUsbTransportCounterDelta(
                        firstUsbTransportSample.EventDispatchedCount, lastUsbTransportSample.EventDispatchedCount),
                    appReportCompleted = GetUsbTransportCounterDelta(
                        firstUsbTransportSample.AppReportCompletedCount, lastUsbTransportSample.AppReportCompletedCount),
                },
                usbTransportDiagnosticsScope = "EP0 GET_FEATURE counters localize DWC2 completion, TinyUSB ingress/queue/dispatch, and app callback stages. They do not prove host interrupt-IN polling or on-wire ACK delivery.",
                wifiLastSample = lastWifiSample is null ? null : new
                {
                    role = lastWifiSample.Role,
                    mode = lastWifiSample.Mode,
                    channel = lastWifiSample.Channel,
                    flags = lastWifiSample.Flags,
                    apClientCount = lastWifiSample.ApClientCount,
                    localIpv4 = (lastWifiSample.Flags & 2) != 0
                        ? FormatIpv4(lastWifiSample.LocalIpv4) : null,
                    localUdpPort = lastWifiSample.LocalUdpPort,
                    peerIpv4 = (lastWifiSample.Flags & 32) != 0
                        ? FormatIpv4(lastWifiSample.PeerIpv4) : null,
                    peerUdpPort = lastWifiSample.PeerUdpPort,
                    apBssidPseudonym = (lastWifiSample.Flags & 8) != 0
                        ? FormatIdentifierPseudonym(lastWifiSample.ApBssidHash32, pseudonymSalt) : null,
                    stationMacPseudonym = (lastWifiSample.Flags & 16) != 0
                        ? FormatIdentifierPseudonym(lastWifiSample.StationMacHash32, pseudonymSalt) : null,
                    lastUdpEventUptimeMs = lastWifiSample.LastUdpEventMs,
                    udpWorkerHeartbeatUptimeMs = lastWifiSample.UdpWorkerHeartbeatMs,
                    wifiJoinEvents = lastWifiSample.WifiJoinEvents,
                    wifiLeaveEvents = lastWifiSample.WifiLeaveEvents,
                    socketErrors = lastWifiSample.SocketErrors,
                    lastSocketErrno = lastWifiSample.LastSocketErrno,
                    rssiDbm = lastWifiSample.RssiDbm,
                    samplePeriodMs = lastWifiSample.SamplePeriodMs,
                },
                identifierPseudonymization = "HMAC-SHA256 truncated to 64 bits; trial scoped; salt omitted",
                pseudonymSaltSupplied = !string.IsNullOrWhiteSpace(pseudonymSaltHex),
                rawReportsPath = Path.GetFileName(fullPath),
            };
            writer.WriteLine(JsonSerializer.Serialize(new { summary }));
            Console.WriteLine(JsonSerializer.Serialize(summary, new JsonSerializerOptions { WriteIndented = true }));
            return overallOutcome == "PASS" ? 0 : 4;
        }
    }

    public static int Capture(string productContains, int seconds, string outputPath,
        string? pnpInstanceId = null)
    {
        if (string.IsNullOrWhiteSpace(productContains) || seconds is < 1 or > 3600)
            return 2;

        var roleMatches = DeviceList.Local.GetHidDevices(VendorId, ProductId)
            .Where(d => (d.GetProductName() ?? "").Contains(productContains, StringComparison.OrdinalIgnoreCase))
            .ToArray();
        var pnpCandidates = pnpInstanceId is null ? [] : roleMatches
            .Select((device, index) => new
            {
                Device = device,
                Index = index,
                FeatureReportLength = device.GetMaxFeatureReportLength(),
                PnpInstanceId = GetPnpInstanceId(device.DevicePath),
            })
            .Where(candidate => string.Equals(candidate.PnpInstanceId, pnpInstanceId,
                StringComparison.OrdinalIgnoreCase))
            .ToArray();
        var featureCandidates = roleMatches
            .Select((device, index) => new
            {
                Device = device,
                Index = index,
                FeatureReportLength = device.GetMaxFeatureReportLength(),
            })
            .Where(candidate => SupportsDiagnosticsFeatureReport(candidate.FeatureReportLength))
            .ToArray();
        var selected = pnpInstanceId is not null
            ? pnpCandidates.Length == 1
                ? new
                {
                    pnpCandidates[0].Device,
                    pnpCandidates[0].Index,
                    pnpCandidates[0].FeatureReportLength,
                    SelectionPolicy = "pnp_instance_id",
                }
                : null
            : roleMatches.Length == 1
            ? new
            {
                Device = roleMatches[0],
                Index = 0,
                FeatureReportLength = roleMatches[0].GetMaxFeatureReportLength(),
                SelectionPolicy = "unique_role_name",
            }
            : featureCandidates.Length == 1
                ? new
                {
                    featureCandidates[0].Device,
                    featureCandidates[0].Index,
                    featureCandidates[0].FeatureReportLength,
                    SelectionPolicy = "unique_diagnostic_feature_capability",
                }
                : null;
        if (selected is null)
        {
            Console.Error.WriteLine(JsonSerializer.Serialize(new
            {
                outcome = "NOT-RUN",
                reason = roleMatches.Length == 0
                    ? "No HID interface matches the requested role product name."
                    : pnpInstanceId is not null
                        ? "The supplied PnP interface does not identify exactly one requested role HID interface."
                        : "Multiple role interfaces are present and diagnostic Feature capability does not identify exactly one.",
                productContains,
                matchingInterfaceCount = roleMatches.Length,
                featureCandidateCount = featureCandidates.Length,
                pnpInstanceIdSupplied = pnpInstanceId is not null,
                pnpInstanceIdOmitted = true,
                interfaces = roleMatches.Select((device, index) => new
                {
                    index,
                    product = device.GetProductName(),
                    featureReportLength = device.GetMaxFeatureReportLength(),
                    pathOmitted = true,
                }),
            }));
            return 3;
        }

        var device = selected.Device;
        var expectedRole = productContains.Contains("Source", StringComparison.OrdinalIgnoreCase) ? (byte)1 :
            productContains.Contains("Sink", StringComparison.OrdinalIgnoreCase) ? (byte)2 : (byte)0;
        if (!device.TryOpen(out var stream))
        {
            Console.Error.WriteLine(JsonSerializer.Serialize(new
            {
                outcome = "NOT-RUN",
                reason = "The selected HID status interface could not be opened.",
                product = device.GetProductName(),
                selectedInterfaceIndex = selected.Index,
                selectionPolicy = selected.SelectionPolicy,
                pnpInstanceIdSupplied = pnpInstanceId is not null,
                pnpInstanceIdOmitted = true,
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
                matchingInterfaceCount = roleMatches.Length,
                selectedInterfaceIndex = selected.Index,
                featureReportLength = selected.FeatureReportLength,
                selectionPolicy = selected.SelectionPolicy,
                pnpInstanceIdSupplied = pnpInstanceId is not null,
                pnpInstanceIdOmitted = true,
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

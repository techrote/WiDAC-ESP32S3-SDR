using System.Buffers.Binary;
using System.Diagnostics;
using System.Text.Json;
using HidSharp;

internal static class HidDiagnostics
{
    private const int VendorId = 0x303A;
    private const int ProductId = 0x82D0;
    private const int PayloadBytes = 56;
    private const byte StatusReportId = 2;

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

        if (GetCaptureOutcome(50, 0, 0, 0) != "PASS" ||
            GetCaptureOutcome(0, 5, 0, 0) != "FAIL" ||
            GetCaptureOutcome(20, 1, 0, 0) != "FAIL" ||
            GetCaptureOutcome(20, 0, 1, 0) != "FAIL" ||
            GetCaptureOutcome(20, 0, 0, 1) != "FAIL" ||
            GetCaptureOutcome(1, 0, 0, 0) != "INCONCLUSIVE")
            return SelfCheckFailure("HID capture verdict accepted a missing or discontinuous status stream.");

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
            sequenceGapsFail = true,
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
            var malformedCount = 0;
            var sequenceGaps = 0;
            ushort? previousSequence = null;
            byte? reportVersion = null;
            byte? role = null;
            uint[]? firstCounters = null;
            uint[]? lastCounters = null;
            long reportCount = 0;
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
                object record = currentVersion == 1
                    ? new
                    {
                        elapsedSeconds = watch.Elapsed.TotalSeconds,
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
                        elapsedSeconds = watch.Elapsed.TotalSeconds,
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
                        elapsedSeconds = watch.Elapsed.TotalSeconds,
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
                durationSeconds = watch.Elapsed.TotalSeconds,
                statusReports = reportCount,
                reportVersion,
                inputTimeouts = timeoutCount,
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

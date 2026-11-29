internal sealed record CaptureQualificationInput(
    int RequestedSeconds,
    int SampleRate,
    int? NegotiatedBufferFrames,
    long CapturedFrames,
    long CapturedBytes,
    long DevicePositionDiscontinuityCount,
    long DataDiscontinuityPacketCount,
    long TimestampErrorPacketCount,
    long BufferErrorCount,
    long SilentPacketCount,
    long HostServiceDeadlineMissCount,
    long EventTimeoutCount,
    bool SequenceOracleEnabled,
    string? SequenceOracleOutcome,
    string? Error);

internal sealed record CaptureQualificationResult(
    long RequestedFrames,
    long FrameCountToleranceFrames,
    long MinimumRequiredFrames,
    bool EnoughFrames,
    string RecordingDisposition,
    string StrictOutcome,
    string[] StrictOutcomeReasons)
{
    public object ToObject() => new
    {
        requestedFrames = RequestedFrames,
        frameCountToleranceFrames = FrameCountToleranceFrames,
        minimumRequiredFrames = MinimumRequiredFrames,
        enoughFrames = EnoughFrames,
        recordingDisposition = RecordingDisposition,
        strictOutcome = StrictOutcome,
        strictOutcomeReasons = StrictOutcomeReasons,
    };
}

internal static class CaptureQualification
{
    private const int MaximumBoundaryToleranceMilliseconds = 10;
    private const int SelfCheckSampleRate = 48_000;
    private const int SelfCheckRequestedSeconds = 10;
    private const int SelfCheckBufferFrames = 480;

    public static CaptureQualificationResult Evaluate(CaptureQualificationInput input)
    {
        if (input.RequestedSeconds <= 0) throw new ArgumentOutOfRangeException(nameof(input.RequestedSeconds));
        if (input.SampleRate <= 0) throw new ArgumentOutOfRangeException(nameof(input.SampleRate));
        if (input.NegotiatedBufferFrames is < 0) throw new ArgumentOutOfRangeException(nameof(input.NegotiatedBufferFrames));
        if (input.CapturedFrames < 0) throw new ArgumentOutOfRangeException(nameof(input.CapturedFrames));
        if (input.CapturedBytes < 0) throw new ArgumentOutOfRangeException(nameof(input.CapturedBytes));
        ValidateCounter(input.DevicePositionDiscontinuityCount, nameof(input.DevicePositionDiscontinuityCount));
        ValidateCounter(input.DataDiscontinuityPacketCount, nameof(input.DataDiscontinuityPacketCount));
        ValidateCounter(input.TimestampErrorPacketCount, nameof(input.TimestampErrorPacketCount));
        ValidateCounter(input.BufferErrorCount, nameof(input.BufferErrorCount));
        ValidateCounter(input.SilentPacketCount, nameof(input.SilentPacketCount));
        ValidateCounter(input.HostServiceDeadlineMissCount, nameof(input.HostServiceDeadlineMissCount));
        ValidateCounter(input.EventTimeoutCount, nameof(input.EventTimeoutCount));

        var requestedFrames = checked((long)input.RequestedSeconds * input.SampleRate);
        var maximumBoundaryFrames = checked(((long)input.SampleRate * MaximumBoundaryToleranceMilliseconds + 999) / 1000);
        var frameCountToleranceFrames = Math.Min(requestedFrames,
            Math.Min(input.NegotiatedBufferFrames ?? 0, maximumBoundaryFrames));
        var minimumRequiredFrames = requestedFrames - frameCountToleranceFrames;
        var enoughFrames = input.CapturedFrames >= minimumRequiredFrames;
        var recordingDisposition = input.Error is null && input.CapturedBytes > 0 ? "PASS" : "FAIL";

        var failures = new List<string>();
        var inconclusive = new List<string>();

        if (input.Error is not null)
        {
            if (input.CapturedBytes > 0) failures.Add("capture_error");
            else inconclusive.Add("capture_error_before_audio");
        }
        if (!(input.Error is not null && input.CapturedBytes == 0) && !enoughFrames)
            failures.Add("insufficient_captured_frames");

        AddIfPositive(failures, input.DevicePositionDiscontinuityCount, "device_position_discontinuity");
        AddIfPositive(failures, input.DataDiscontinuityPacketCount, "wasapi_data_discontinuity");
        AddIfPositive(failures, input.TimestampErrorPacketCount, "wasapi_timestamp_error");
        AddIfPositive(failures, input.BufferErrorCount, "wasapi_buffer_error");
        AddIfPositive(failures, input.SilentPacketCount, "wasapi_silent_packet");
        AddIfPositive(failures, input.HostServiceDeadlineMissCount, "host_service_deadline_miss");

        if (input.EventTimeoutCount > 0) inconclusive.Add("event_wait_timeout");
        if (!input.SequenceOracleEnabled)
            inconclusive.Add("sequence_oracle_not_enabled");
        else if (string.Equals(input.SequenceOracleOutcome, "FAIL", StringComparison.OrdinalIgnoreCase))
            failures.Add("sequence_oracle_failure");
        else if (!string.Equals(input.SequenceOracleOutcome, "PASS", StringComparison.OrdinalIgnoreCase))
            inconclusive.Add("sequence_oracle_not_passed");

        var outcome = failures.Count > 0 ? "FAIL" : inconclusive.Count > 0 ? "INCONCLUSIVE" : "PASS";
        return new CaptureQualificationResult(requestedFrames, frameCountToleranceFrames,
            minimumRequiredFrames, enoughFrames, recordingDisposition, outcome,
            [.. failures, .. inconclusive]);
    }

    public static object SelfCheck()
    {
        const long requestedFrames = SelfCheckSampleRate * SelfCheckRequestedSeconds;
        const long minimumFrames = requestedFrames - SelfCheckBufferFrames;

        var boundaryPass = Evaluate(CreateInput(minimumFrames));
        var oneFrameShort = Evaluate(CreateInput(minimumFrames - 1));
        var former95Percent = Evaluate(CreateInput(requestedFrames * 95 / 100));
        var bufferError = Evaluate(CreateInput(minimumFrames, bufferErrors: 1));
        var silentPacket = Evaluate(CreateInput(minimumFrames, silentPackets: 1));
        var deadlineMiss = Evaluate(CreateInput(minimumFrames, deadlineMisses: 1));
        var positionGap = Evaluate(CreateInput(minimumFrames, positionDiscontinuities: 1));
        var dataDiscontinuity = Evaluate(CreateInput(minimumFrames, dataDiscontinuities: 1));
        var timestampError = Evaluate(CreateInput(minimumFrames, timestampErrors: 1));
        var eventTimeout = Evaluate(CreateInput(minimumFrames, eventTimeouts: 1));
        var missingOracle = Evaluate(CreateInput(minimumFrames, sequenceOracleEnabled: false, sequenceOracleOutcome: null));
        var failedOracle = Evaluate(CreateInput(minimumFrames, sequenceOracleOutcome: "FAIL"));
        var unavailableOracle = Evaluate(CreateInput(minimumFrames, sequenceOracleOutcome: "INCONCLUSIVE"));
        var noDataAfterError = Evaluate(CreateInput(0, bytes: 0, error: "device unavailable"));

        Require(boundaryPass.StrictOutcome == "PASS" && boundaryPass.EnoughFrames,
            "A clean capture at the declared one-buffer boundary must pass.");
        Require(oneFrameShort.StrictOutcome == "FAIL" && !oneFrameShort.EnoughFrames,
            "A capture one frame beyond the declared boundary tolerance must fail.");
        Require(former95Percent.StrictOutcome == "FAIL" && former95Percent.RecordingDisposition == "PASS",
            "The former 95 percent allowance must fail strict qualification while preserving its captured recording.");
        Require(bufferError.StrictOutcome == "FAIL" && bufferError.StrictOutcomeReasons.Contains("wasapi_buffer_error"),
            "A WASAPI buffer error must prevent strict PASS.");
        Require(silentPacket.StrictOutcome == "FAIL" && silentPacket.StrictOutcomeReasons.Contains("wasapi_silent_packet"),
            "A WASAPI silent packet must prevent strict PASS.");
        Require(deadlineMiss.StrictOutcome == "FAIL" && deadlineMiss.StrictOutcomeReasons.Contains("host_service_deadline_miss"),
            "A host service deadline miss must prevent strict PASS.");
        Require(positionGap.StrictOutcome == "FAIL" && dataDiscontinuity.StrictOutcome == "FAIL" && timestampError.StrictOutcome == "FAIL",
            "Position gaps, data discontinuities and timestamp errors must prevent strict PASS.");
        Require(eventTimeout.StrictOutcome == "INCONCLUSIVE",
            "An event wait timeout must prevent strict PASS and remain inconclusive.");
        Require(missingOracle.StrictOutcome == "INCONCLUSIVE" && failedOracle.StrictOutcome == "FAIL" &&
                unavailableOracle.StrictOutcome == "INCONCLUSIVE",
            "Strict PASS must require an enabled, passing sequence oracle.");
        Require(noDataAfterError.StrictOutcome == "INCONCLUSIVE" && noDataAfterError.RecordingDisposition == "FAIL",
            "A capture error before any audio must be inconclusive rather than a successful qualification.");

        return new
        {
            outcome = "PASS",
            boundaryPass = boundaryPass.ToObject(),
            negativeChecks = new
            {
                oneFrameBeyondToleranceRejected = oneFrameShort.StrictOutcome == "FAIL",
                former95PercentThresholdRejected = former95Percent.StrictOutcome == "FAIL",
                partialRecordingRetained = former95Percent.RecordingDisposition == "PASS",
                bufferErrorRejected = bufferError.StrictOutcome == "FAIL",
                silentPacketRejected = silentPacket.StrictOutcome == "FAIL",
                hostServiceDeadlineMissRejected = deadlineMiss.StrictOutcome == "FAIL",
                positionGapRejected = positionGap.StrictOutcome == "FAIL",
                dataDiscontinuityRejected = dataDiscontinuity.StrictOutcome == "FAIL",
                timestampErrorRejected = timestampError.StrictOutcome == "FAIL",
                eventTimeoutCannotPass = eventTimeout.StrictOutcome == "INCONCLUSIVE",
                missingOracleCannotPass = missingOracle.StrictOutcome == "INCONCLUSIVE",
                failedOracleRejected = failedOracle.StrictOutcome == "FAIL",
                unavailableOracleCannotPass = unavailableOracle.StrictOutcome == "INCONCLUSIVE",
                noDataErrorNotQualified = noDataAfterError.StrictOutcome == "INCONCLUSIVE",
            },
        };
    }

    private static CaptureQualificationInput CreateInput(long capturedFrames, long? bytes = null,
        long positionDiscontinuities = 0, long dataDiscontinuities = 0, long timestampErrors = 0,
        long bufferErrors = 0, long silentPackets = 0, long deadlineMisses = 0, long eventTimeouts = 0,
        bool sequenceOracleEnabled = true, string? sequenceOracleOutcome = "PASS", string? error = null) =>
        new(SelfCheckRequestedSeconds, SelfCheckSampleRate, SelfCheckBufferFrames,
            capturedFrames, bytes ?? checked(capturedFrames * 4), positionDiscontinuities,
            dataDiscontinuities, timestampErrors, bufferErrors, silentPackets, deadlineMisses,
            eventTimeouts, sequenceOracleEnabled, sequenceOracleOutcome, error);

    private static void AddIfPositive(List<string> failures, long count, string reason)
    {
        if (count > 0) failures.Add(reason);
    }

    private static void ValidateCounter(long value, string name)
    {
        if (value < 0) throw new ArgumentOutOfRangeException(name);
    }

    private static void Require(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException(message);
    }
}

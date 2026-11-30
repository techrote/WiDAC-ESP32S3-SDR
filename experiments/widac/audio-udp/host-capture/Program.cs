using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text.Json;
using NAudio.CoreAudioApi;
using NAudio.Wave;

static int Usage()
{
    Console.Error.WriteLine("Usage:\n  UsbAudioCapture --list\n  UsbAudioCapture --self-check\n  UsbAudioCapture --analyze-sequence capture.raw\n  UsbAudioCapture --probe --device-id \"exact MMDevice endpoint ID\"\n  UsbAudioCapture --device-id \"exact MMDevice endpoint ID\" --mode shared|exclusive --seconds N --output capture.wav [--format mix|pcm16|pcm16-extensible] [--implementation naudio|direct-client] [--strict-continuity true|false] [--sequence-oracle true|false] [--raw-shared true|false] [--shared-category-only true|false]");
    return 2;
}

if (args.Length == 1 && args[0] == "--self-check")
{
    var sequenceChecks = ContinuityOracle.SelfCheck();
    var endpointChecks = EndpointSelection.SelfCheck();
    Console.WriteLine(JsonSerializer.Serialize(new
    {
        schema = "usb-audio-capture-self-check-v3",
        outcome = "PASS",
        hardwareAccessed = false,
        continuityOracle = sequenceChecks,
        endpointSelection = endpointChecks,
        captureQualification = CaptureQualification.SelfCheck(),
    }, new JsonSerializerOptions { WriteIndented = true }));
    return 0;
}

if (args.Length == 2 && args[0] == "--analyze-sequence")
{
    var rawPath = Path.GetFullPath(args[1]);
    var pcm = File.ReadAllBytes(rawPath);
    var analysis = ContinuityOracle.AnalyzePcm16Stereo(pcm);
    var analysisReceipt = new
    {
        schema = "usb-audio-continuity-oracle-analysis-v1",
        evidenceClass = "HOST-ANALYSIS",
        input = Path.GetFileName(rawPath),
        inputBytes = pcm.Length,
        inputSha256 = Convert.ToHexString(SHA256.HashData(pcm)).ToLowerInvariant(),
        result = analysis.ToObject(),
    };
    var analysisReceiptPath = Path.ChangeExtension(rawPath, ".sequence.json");
    File.WriteAllText(analysisReceiptPath, JsonSerializer.Serialize(analysisReceipt, new JsonSerializerOptions { WriteIndented = true }));
    Console.WriteLine(JsonSerializer.Serialize(analysisReceipt, new JsonSerializerOptions { WriteIndented = true }));
    return analysis.Outcome switch { "PASS" => 0, "FAIL" => 3, _ => 4 };
}

if (args.Length == 1 && args[0] == "--list")
{
    using var enumerator = new MMDeviceEnumerator();
    var endpoints = enumerator.EnumerateAudioEndPoints(DataFlow.Capture, DeviceState.Active);
    foreach (var endpoint in endpoints)
    {
        using (endpoint)
        {
            var format = endpoint.AudioClient.MixFormat;
            Console.WriteLine($"{endpoint.FriendlyName}\t{endpoint.ID}\t{format.SampleRate} Hz\t{format.Channels} ch\t{format.Encoding}\t{format.BitsPerSample} bit");
        }
    }
    return 0;
}

string? Option(string name)
{
    var index = Array.IndexOf(args, name);
    return index >= 0 && index + 1 < args.Length ? args[index + 1] : null;
}

if (args.Length == 3 && args[0] == "--probe" && args[1] is "--device" or "--device-id")
{
    using var probeEnumerator = new MMDeviceEnumerator();
    var endpoints = probeEnumerator.EnumerateAudioEndPoints(DataFlow.Capture, DeviceState.Active);
    var probeMatches = args[1] == "--device-id"
        ? endpoints.Where(d => string.Equals(d.ID, args[2], StringComparison.OrdinalIgnoreCase)).ToArray()
        : endpoints.Where(d => string.Equals(d.FriendlyName, args[2], StringComparison.OrdinalIgnoreCase)).ToArray();
    if (probeMatches.Length != 1)
    {
        foreach (var endpoint in endpoints) endpoint.Dispose();
        Console.Error.WriteLine($"Expected one exact active endpoint selection, found {probeMatches.Length}.");
        return 3;
    }
    using var probeEndpoint = probeMatches[0];
    foreach (var other in endpoints.Where(d => !ReferenceEquals(d, probeEndpoint))) other.Dispose();
    using var client = probeEndpoint.AudioClient;
    var probeFormats = new WaveFormat[]
    {
        client.MixFormat,
        new WaveFormat(48000, 16, 2),
        new WaveFormatExtensible(48000, 16, 2),
    };
    var support = new List<object>();
    foreach (var format in probeFormats)
    {
        foreach (var shareMode in new[] { AudioClientShareMode.Shared, AudioClientShareMode.Exclusive })
        {
            try
            {
                support.Add(new { format = format.ToString(), mode = shareMode.ToString(), supported = client.IsFormatSupported(shareMode, format) });
            }
            catch (Exception exception)
            {
                support.Add(new { format = format.ToString(), mode = shareMode.ToString(), supported = false, error = exception.Message });
            }
        }
    }
    Console.WriteLine(JsonSerializer.Serialize(new
    {
        endpointName = probeEndpoint.FriendlyName,
        mixFormat = client.MixFormat.ToString(),
        defaultDevicePeriodMs = client.DefaultDevicePeriod / 10000.0,
        minimumDevicePeriodMs = client.MinimumDevicePeriod / 10000.0,
        endpointVolume = new
        {
            masterVolumeScalar = probeEndpoint.AudioEndpointVolume.MasterVolumeLevelScalar,
            muted = probeEndpoint.AudioEndpointVolume.Mute,
        },
        formatSupport = support,
    }, new JsonSerializerOptions { WriteIndented = true }));
    return 0;
}

var deviceName = Option("--device");
var deviceId = Option("--device-id");
var modeText = Option("--mode");
var outputPath = Option("--output");
var mode = modeText?.ToLowerInvariant() switch
{
    "shared" => AudioClientShareMode.Shared,
    "exclusive" => AudioClientShareMode.Exclusive,
    _ => (AudioClientShareMode?)null,
};
var defaultEventSync = true;
var eventSync = (Option("--event-sync") ?? defaultEventSync.ToString()).Equals("true", StringComparison.OrdinalIgnoreCase);
var defaultBufferMs = mode == AudioClientShareMode.Exclusive ? 10 : 100;
var bufferMs = int.TryParse(Option("--buffer-ms") ?? defaultBufferMs.ToString(), out var parsedBufferMs) ? parsedBufferMs : 0;
if ((deviceName is null && deviceId is null) || modeText is null || outputPath is null || !int.TryParse(Option("--seconds"), out var seconds) || seconds is < 1 or > 1800)
    return Usage();
if (mode is null || bufferMs is < 1 or > 1000)
    return Usage();
var formatText = (Option("--format") ?? (mode == AudioClientShareMode.Exclusive ? "pcm16" : "mix")).ToLowerInvariant();
var implementation = (Option("--implementation") ??
    (mode == AudioClientShareMode.Exclusive ? "direct-client" : "naudio")).ToLowerInvariant();
var strictContinuityText = Option("--strict-continuity") ?? "false";
if (!bool.TryParse(strictContinuityText, out var strictContinuity))
    return Usage();
var sequenceOracleText = Option("--sequence-oracle") ?? "false";
if (!bool.TryParse(sequenceOracleText, out var sequenceOracle))
    return Usage();
var rawSharedModeText = Option("--raw-shared") ?? "false";
if (!bool.TryParse(rawSharedModeText, out var rawSharedMode))
    return Usage();
var sharedCategoryOnlyText = Option("--shared-category-only") ?? "false";
if (!bool.TryParse(sharedCategoryOnlyText, out var sharedCategoryOnly) || (rawSharedMode && sharedCategoryOnly))
    return Usage();

using var deviceEnumerator = new MMDeviceEnumerator();
MMDevice selectedEndpoint;
if (deviceId is not null)
{
    try
    {
        selectedEndpoint = deviceEnumerator.GetDevice(deviceId);
    }
    catch (Exception exception) when (exception is COMException or ArgumentException)
    {
        Console.Error.WriteLine(JsonSerializer.Serialize(new
        {
            outcome = "NOT-RUN",
            errorType = exception.GetType().Name,
            errorHResult = $"0x{exception.HResult:X8}",
            reason = "The selected MMDevice ID is unavailable. Re-list endpoints and verify the physical PnP parent.",
        }));
        return 3;
    }
    if (!EndpointSelection.IsEligible(ToDescriptor(selectedEndpoint), deviceName, deviceId))
    {
        selectedEndpoint.Dispose();
        Console.Error.WriteLine(JsonSerializer.Serialize(new
        {
            outcome = "NOT-RUN",
            reason = "The selected MMDevice ID is inactive, is not a capture endpoint, or does not match the supplied name.",
        }));
        return 3;
    }
}
else
{
    var devices = deviceEnumerator.EnumerateAudioEndPoints(DataFlow.Capture, DeviceState.Active);
    var matches = devices.Where(d => EndpointSelection.IsEligible(ToDescriptor(d), deviceName, null)).ToArray();
    if (!EndpointSelection.HasUniqueMatch(devices.Select(ToDescriptor), deviceName, null))
    {
        Console.Error.WriteLine($"Expected one exact active capture endpoint named '{deviceName}', found {matches.Length}. Use --list and select by --device-id.");
        foreach (var endpoint in devices) endpoint.Dispose();
        return 3;
    }
    selectedEndpoint = matches[0];
    foreach (var endpoint in devices.Where(d => !ReferenceEquals(d, selectedEndpoint))) endpoint.Dispose();
}

static AudioEndpointDescriptor ToDescriptor(MMDevice endpoint) => new(
    endpoint.ID,
    endpoint.FriendlyName,
    endpoint.State == DeviceState.Active,
    endpoint.DataFlow == DataFlow.Capture);

using var selectedDevice = selectedEndpoint;
if (implementation == "direct-client")
{
    if (rawSharedMode && mode != AudioClientShareMode.Shared)
    {
        Console.Error.WriteLine("Raw processing mode is available only for shared capture.");
        return Usage();
    }
    if (sharedCategoryOnly && mode != AudioClientShareMode.Shared)
    {
        Console.Error.WriteLine("Shared category-only properties are available only for shared capture.");
        return Usage();
    }
    WaveFormat directFormat;
    if (formatText == "mix")
    {
        using var formatClient = selectedDevice.AudioClient;
        directFormat = formatClient.MixFormat;
    }
    else
    {
        directFormat = formatText switch
        {
            "pcm16" => new WaveFormat(48000, 16, 2),
            "pcm16-extensible" => new WaveFormatExtensible(48000, 16, 2),
            _ => throw new ArgumentException("The direct-client path requires mix, pcm16 or pcm16-extensible format."),
        };
    }
    return DirectWasapiCapture.Run(selectedDevice.ID, selectedDevice.FriendlyName, directFormat, mode.Value,
        rawSharedMode, rawSharedMode || sharedCategoryOnly,
        bufferMs, seconds, outputPath, strictContinuity, sequenceOracle);
}
if (implementation != "naudio")
    return Usage();
if (mode == AudioClientShareMode.Exclusive)
{
    Console.Error.WriteLine("Exclusive capture must use the direct-client GetBuffer/ReleaseBuffer path; the NAudio WasapiCapture loop is shared-mode only for this utility.");
    return Usage();
}
if (strictContinuity)
{
    Console.Error.WriteLine("Strict continuity is available only with the exclusive direct-client recorder.");
    return Usage();
}
if (sequenceOracle)
{
    Console.Error.WriteLine("The frame-index sequence oracle is available only with the exclusive direct-client recorder.");
    return Usage();
}

using var capture = new WasapiCapture(selectedDevice, useEventSync: eventSync, audioBufferMillisecondsLength: bufferMs)
{
    ShareMode = mode.Value,
};
if (formatText == "pcm16")
    capture.WaveFormat = new WaveFormat(48000, 16, 2);
else if (formatText == "pcm16-extensible")
    capture.WaveFormat = new WaveFormatExtensible(48000, 16, 2);
else if (formatText != "mix")
    return Usage();

var fullOutputPath = Path.GetFullPath(outputPath);
Directory.CreateDirectory(Path.GetDirectoryName(fullOutputPath)!);
long writtenBytes = 0;
long callbackCount = 0;
long firstDataTimestamp = 0;
long lastDataTimestamp = 0;
Exception? callbackException = null;
var stopped = new TaskCompletionSource<Exception?>(TaskCreationOptions.RunContinuationsAsynchronously);
using var writer = new WaveFileWriter(fullOutputPath, capture.WaveFormat);
capture.DataAvailable += (_, eventArgs) =>
{
    try
    {
        if (Interlocked.CompareExchange(ref firstDataTimestamp, Stopwatch.GetTimestamp(), 0) == 0) { }
        Interlocked.Exchange(ref lastDataTimestamp, Stopwatch.GetTimestamp());
        writer.Write(eventArgs.Buffer, 0, eventArgs.BytesRecorded);
        Interlocked.Add(ref writtenBytes, eventArgs.BytesRecorded);
        Interlocked.Increment(ref callbackCount);
    }
    catch (Exception exception)
    {
        callbackException = exception;
        capture.StopRecording();
    }
};
capture.RecordingStopped += (_, eventArgs) => stopped.TrySetResult(eventArgs.Exception ?? callbackException);

var requestedSeconds = seconds;
var startedAt = DateTimeOffset.UtcNow;
var stopwatch = Stopwatch.StartNew();
Exception? stopException = null;
var recordingStarted = false;
DateTimeOffset? streamStartedUtc = null;
DateTimeOffset? streamStoppedUtc = null;
try
{
    capture.StartRecording();
    recordingStarted = true;
    streamStartedUtc = DateTimeOffset.UtcNow;
    await Task.Delay(TimeSpan.FromSeconds(requestedSeconds));
    capture.StopRecording();
    streamStoppedUtc = DateTimeOffset.UtcNow;
    stopException = await stopped.Task.WaitAsync(TimeSpan.FromSeconds(10));
}
catch (Exception exception)
{
    stopException = exception;
    if (recordingStarted && !stopped.Task.IsCompleted)
    {
        try
        {
            capture.StopRecording();
            streamStoppedUtc = DateTimeOffset.UtcNow;
            await stopped.Task.WaitAsync(TimeSpan.FromSeconds(10));
        }
        catch (Exception stopFailure)
        {
            stopException = new AggregateException(exception, stopFailure);
        }
    }
}
stopwatch.Stop();

var formatDetails = capture.WaveFormat;
var bytesPerFrame = Math.Max(1, formatDetails.BlockAlign);
var capturedFrames = writtenBytes / bytesPerFrame;
var mediaDurationSeconds = (double)capturedFrames / formatDetails.SampleRate;
var receipt = new
{
    tool = "UsbAudioCapture",
    toolVersion = "1.1.0",
    deviceName,
    mode = mode.ToString(),
    requestedFormat = formatText,
    requestedSeconds,
    bufferMilliseconds = bufferMs,
    eventSync,
    streamStartedUtc,
    streamStoppedUtc,
    hostElapsedSeconds = stopwatch.Elapsed.TotalSeconds,
    startedUtc = startedAt,
    waveFormat = new
    {
        format = formatDetails.ToString(),
        encoding = formatDetails.Encoding.ToString(),
        sampleRate = formatDetails.SampleRate,
        channels = formatDetails.Channels,
        bitsPerSample = formatDetails.BitsPerSample,
        blockAlign = formatDetails.BlockAlign,
    },
    callbackCount,
    bytesWritten = writtenBytes,
    capturedFrames,
    wavDurationSeconds = mediaDurationSeconds,
    callbackDataSpanSeconds = firstDataTimestamp == 0 ? 0 : (double)(lastDataTimestamp - firstDataTimestamp) / Stopwatch.Frequency,
    discontinuities = (string?)null,
    endpointId = (string?)null,
    errorType = stopException?.GetType().Name,
    errorHResult = stopException is null ? (string?)null : $"0x{stopException.HResult:X8}",
    error = stopException?.Message,
    wavPath = Path.GetFileName(fullOutputPath),
};
var receiptPath = Path.ChangeExtension(fullOutputPath, ".receipt.json");
await File.WriteAllTextAsync(receiptPath, JsonSerializer.Serialize(receipt, new JsonSerializerOptions { WriteIndented = true }));
Console.WriteLine(JsonSerializer.Serialize(receipt, new JsonSerializerOptions { WriteIndented = true }));
return stopException is null && writtenBytes > 0 ? 0 : 4;

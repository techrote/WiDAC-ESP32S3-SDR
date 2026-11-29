using System.Buffers.Binary;
using System.Globalization;
using System.Security.Cryptography;
using System.Text.Json;
using NAudio.CoreAudioApi;
using NAudio.Wave;

static int Usage()
{
    Console.Error.WriteLine("WiDACHost --list | --hid-list | --hid-self-check | --hid-capture --product-contains TEXT --seconds N --output PATH | --hid-window --log PATH --start-utc ISO8601 --end-utc ISO8601 | --generate --wav PATH --seconds N [--first-sequence N] | --generate-tone --wav PATH --seconds N [--frequency Hz] [--amplitude 0..0.5] | --analyze-tone --wav PATH [--frequency Hz] [--window-ms N] [--skip-seconds N] | --play --device-id ID --wav PATH --ready-file PATH [--buffer-ms N]");
    return 2;
}

static string Sha256(string path) => Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(path))).ToLowerInvariant();

static byte SequenceChecksum(uint sequence)
{
    byte crc = 0xA7;
    for (var byteIndex = 0; byteIndex < 3; byteIndex++)
    {
        crc ^= (byte)(sequence >> (byteIndex * 8));
        for (var bit = 0; bit < 8; bit++)
            crc = (byte)((crc & 0x80) != 0 ? (crc << 1) ^ 0x07 : crc << 1);
    }
    return crc;
}

static void WriteSequenceFrame(Span<byte> output, uint sequence)
{
    var word = (sequence & 0x00FF_FFFFu) | ((uint)SequenceChecksum(sequence) << 24);
    BinaryPrimitives.WriteInt16LittleEndian(output, unchecked((short)(ushort)word));
    BinaryPrimitives.WriteInt16LittleEndian(output[2..], unchecked((short)(ushort)(word >> 16)));
}

static int GenerateTone(string wavPath, int seconds, double frequency, double amplitude)
{
    if (seconds is < 1 or > 3600 || frequency is < 20 or > 10_000 ||
        amplitude is < 0.005 or > 0.5 || double.IsNaN(frequency) || double.IsNaN(amplitude))
        return 2;
    var frames = checked((long)seconds * 48_000);
    var fullPath = Path.GetFullPath(wavPath);
    Directory.CreateDirectory(Path.GetDirectoryName(fullPath)!);
    var rawPath = Path.ChangeExtension(fullPath, ".raw");
    var format = new WaveFormat(48_000, 16, 2);
    using (var writer = new WaveFileWriter(fullPath, format))
    using (var raw = new FileStream(rawPath, FileMode.Create, FileAccess.Write, FileShare.None))
    {
        const int chunkFrames = 4800;
        var chunk = new byte[chunkFrames * 4];
        long written = 0;
        while (written < frames)
        {
            var count = (int)Math.Min(chunkFrames, frames - written);
            for (var i = 0; i < count; i++)
            {
                var sample = (short)Math.Round(amplitude * short.MaxValue *
                    Math.Sin(2.0 * Math.PI * frequency * (written + i) / 48_000));
                BinaryPrimitives.WriteInt16LittleEndian(chunk.AsSpan(i * 4), sample);
                BinaryPrimitives.WriteInt16LittleEndian(chunk.AsSpan(i * 4 + 2), sample);
            }
            writer.Write(chunk, 0, count * 4);
            raw.Write(chunk, 0, count * 4);
            written += count;
        }
    }
    Console.WriteLine(JsonSerializer.Serialize(new
    {
        outcome = "PASS",
        source = Path.GetFileName(fullPath),
        sourceSha256 = Sha256(fullPath),
        sourcePcm = Path.GetFileName(rawPath),
        sourcePcmSha256 = Sha256(rawPath),
        sampleRate = 48_000,
        channels = 2,
        bitsPerSample = 16,
        frames,
        seconds,
        frequencyHz = frequency,
        peakAmplitudeFraction = amplitude,
        purpose = "WiDAC endpoint test; do not route this signal to speakers",
    }));
    return 0;
}

static int AnalyzeTone(string wavPath, double frequency, int windowMs, double skipSeconds)
{
    if (frequency is < 20 or > 10_000 || windowMs is < 5 or > 200 || double.IsNaN(frequency) ||
        skipSeconds is < 0 or > 60 || double.IsNaN(skipSeconds))
        return 2;
    using var reader = new WaveFileReader(Path.GetFullPath(wavPath));
    if (reader.WaveFormat.SampleRate != 48_000 || reader.WaveFormat.Channels != 2 ||
        reader.WaveFormat.BitsPerSample != 16 || reader.WaveFormat.Encoding != WaveFormatEncoding.Pcm)
    {
        Console.Error.WriteLine(JsonSerializer.Serialize(new { outcome = "FAIL", reason = "Capture must be PCM16 stereo 48 kHz." }));
        return 3;
    }

    var expectedBytes = reader.Length;
    var expectedFrames = expectedBytes / reader.WaveFormat.BlockAlign;
    var skipFrames = (long)Math.Round(skipSeconds * 48_000);
    if (skipFrames >= expectedFrames)
    {
        Console.Error.WriteLine(JsonSerializer.Serialize(new { outcome = "FAIL", reason = "The requested analysis boundary leaves no captured frames." }));
        return 3;
    }
    var windowFrames = 48 * windowMs;
    var windows = new List<double>((int)((expectedFrames + windowFrames - 1) / windowFrames));
    const int toneWindowMs = 250;
    const int toneWindowFrames = 48 * toneWindowMs;
    var toneWindows = new List<double>((int)((expectedFrames + toneWindowFrames - 1) / toneWindowFrames));
    var buffer = new byte[16 * 1024];
    long capturedFrames = 0;
    long analyzedFrames = 0;
    long clipped = 0;
    double totalSquares = 0;
    double windowSquares = 0;
    double weightedToneSquares = 0;
    long toneFramesMeasured = 0;
    int framesInWindow = 0;
    int toneFramesInWindow = 0;
    double left1 = 0, left2 = 0, right1 = 0, right2 = 0;
    var coefficient = 2.0 * Math.Cos(2.0 * Math.PI * frequency / 48_000);
    void FinishToneWindow()
    {
        if (toneFramesInWindow == 0) return;
        var leftPower = Math.Max(0, left1 * left1 + left2 * left2 - coefficient * left1 * left2);
        var rightPower = Math.Max(0, right1 * right1 + right2 * right2 - coefficient * right1 * right2);
        var leftTone = Math.Sqrt(2.0 * leftPower) / toneFramesInWindow;
        var rightTone = Math.Sqrt(2.0 * rightPower) / toneFramesInWindow;
        var toneWindowRms = Math.Sqrt((leftTone * leftTone + rightTone * rightTone) / 2.0);
        toneWindows.Add(toneWindowRms);
        weightedToneSquares += toneWindowRms * toneWindowRms * toneFramesInWindow;
        toneFramesMeasured += toneFramesInWindow;
        toneFramesInWindow = 0;
        left1 = left2 = right1 = right2 = 0;
    }

    while (true)
    {
        var read = reader.Read(buffer, 0, buffer.Length);
        if (read == 0) break;
        if (read % 4 != 0)
        {
            Console.Error.WriteLine(JsonSerializer.Serialize(new { outcome = "FAIL", reason = "Truncated stereo frame." }));
            return 3;
        }
        for (var offset = 0; offset < read; offset += 4)
        {
            capturedFrames++;
            if (capturedFrames <= skipFrames) continue;
            var left = BinaryPrimitives.ReadInt16LittleEndian(buffer.AsSpan(offset));
            var right = BinaryPrimitives.ReadInt16LittleEndian(buffer.AsSpan(offset + 2));
            var l = (double)left;
            var r = (double)right;
            totalSquares += l * l + r * r;
            windowSquares += l * l + r * r;
            framesInWindow++;
            if (Math.Abs((int)left) >= 32760 || Math.Abs((int)right) >= 32760) clipped++;

            var nextLeft = l + coefficient * left1 - left2;
            left2 = left1; left1 = nextLeft;
            var nextRight = r + coefficient * right1 - right2;
            right2 = right1; right1 = nextRight;
            analyzedFrames++;
            toneFramesInWindow++;
            if (toneFramesInWindow == toneWindowFrames)
                FinishToneWindow();
            if (framesInWindow == windowFrames)
            {
                windows.Add(Math.Sqrt(windowSquares / (2.0 * framesInWindow)));
                windowSquares = 0;
                framesInWindow = 0;
            }
        }
    }
    if (framesInWindow > 0)
        windows.Add(Math.Sqrt(windowSquares / (2.0 * framesInWindow)));
    FinishToneWindow();

    var totalRms = analyzedFrames == 0 ? 0 : Math.Sqrt(totalSquares / (2.0 * analyzedFrames));
    var toneRms = toneFramesMeasured == 0 ? 0 : Math.Sqrt(weightedToneSquares / toneFramesMeasured);
    var sortedWindows = windows.Order().ToArray();
    var medianWindowRms = sortedWindows.Length == 0 ? 0 : sortedWindows[sortedWindows.Length / 2];
    var minimumWindowRms = sortedWindows.Length == 0 ? 0 : sortedWindows[0];
    var attenuatedWindows = windows.Count(v => medianWindowRms > 0 && v < medianWindowRms * 0.92);
    var sortedToneWindows = toneWindows.Order().ToArray();
    var medianToneWindowRms = sortedToneWindows.Length == 0 ? 0 : sortedToneWindows[sortedToneWindows.Length / 2];
    var minimumToneWindowRms = sortedToneWindows.Length == 0 ? 0 : sortedToneWindows[0];
    var attenuatedToneWindows = toneWindows.Count(v => medianToneWindowRms > 0 && v < medianToneWindowRms * 0.92);
    var toneRatio = totalRms == 0 ? 0 : toneRms / totalRms;
    var pass = analyzedFrames >= 48_000 && toneRms >= 50 && toneRatio >= 0.8 && clipped == 0 &&
        attenuatedWindows == 0 && attenuatedToneWindows == 0;
    var report = new
    {
        schema = "widac-tone-analysis-v1",
        evidenceClass = "HOST-ANALYSIS",
        outcome = pass ? "PASS" : "FAIL",
        sampleRate = 48_000,
        channels = 2,
        capturedFrames,
        analyzedFrames,
        skippedFrames = skipFrames,
        durationSeconds = capturedFrames / 48_000.0,
        analyzedDurationSeconds = analyzedFrames / 48_000.0,
        frequencyHz = frequency,
        totalRms,
        toneRms,
        toneToTotalRmsRatio = toneRatio,
        toneWindowMs = toneWindowMs,
        medianToneWindowRms,
        minimumToneWindowRms,
        attenuatedToneWindows,
        medianWindowRms,
        minimumWindowRms,
        windowMs,
        attenuatedWindows,
        clippingSamples = clipped,
        recordingSha256 = Sha256(Path.GetFullPath(wavPath)),
        criteria = "After the declared startup exclusion: at least one second, requested-tone energy measured in independent 250 ms windows to tolerate slow clock-rate drift, no clipped samples, and no 20 ms RMS or tone window below 92% of its median. The full recording remains retained and host continuity is checked separately. This does not prove bit identity.",
    };
    Console.WriteLine(JsonSerializer.Serialize(report, new JsonSerializerOptions { WriteIndented = true }));
    return pass ? 0 : 4;
}

var cliArgs = Environment.GetCommandLineArgs().Skip(1).ToArray();
string? Option(string key)
{
    var index = Array.IndexOf(cliArgs, key);
    return index >= 0 && index + 1 < cliArgs.Length ? cliArgs[index + 1] : null;
}

if (cliArgs.Length == 1 && cliArgs[0] == "--list")
{
    using var enumerator = new MMDeviceEnumerator();
    foreach (var flow in new[] { DataFlow.Render, DataFlow.Capture })
    {
        foreach (var endpoint in enumerator.EnumerateAudioEndPoints(flow, DeviceState.Active))
        {
            using (endpoint)
            {
                var format = endpoint.AudioClient.MixFormat;
                Console.WriteLine(JsonSerializer.Serialize(new
                {
                    flow = flow.ToString(),
                    name = endpoint.FriendlyName,
                    id = endpoint.ID,
                    mixFormat = format.ToString(),
                    sampleRate = format.SampleRate,
                    channels = format.Channels,
                }));
            }
        }
    }
    return 0;
}

if (cliArgs.Length == 1 && cliArgs[0] == "--hid-list")
    return HidDiagnostics.List();

if (cliArgs.Length == 1 && cliArgs[0] == "--hid-self-check")
    return HidDiagnostics.SelfCheck();

if (cliArgs.Contains("--generate"))
{
    var wavPath = Option("--wav");
    if (wavPath is null || !int.TryParse(Option("--seconds"), out var seconds) || seconds is < 1 or > 3600)
        return Usage();
    var firstSequence = uint.TryParse(Option("--first-sequence"), out var parsedFirst)
        ? parsedFirst & 0x00FF_FFFFu
        : 0u;
    var frames = checked((long)seconds * 48_000);
    var fullPath = Path.GetFullPath(wavPath);
    Directory.CreateDirectory(Path.GetDirectoryName(fullPath)!);
    var rawPath = Path.ChangeExtension(fullPath, ".raw");
    var format = new WaveFormat(48_000, 16, 2);
    using (var writer = new WaveFileWriter(fullPath, format))
    using (var raw = new FileStream(rawPath, FileMode.Create, FileAccess.Write, FileShare.None))
    {
        const int chunkFrames = 4800;
        var chunk = new byte[chunkFrames * 4];
        long written = 0;
        while (written < frames)
        {
            var count = (int)Math.Min(chunkFrames, frames - written);
            for (var i = 0; i < count; i++)
            {
                var sequence = (firstSequence + (uint)(written + i)) & 0x00FF_FFFFu;
                WriteSequenceFrame(chunk.AsSpan(i * 4, 4), sequence);
            }
            writer.Write(chunk, 0, count * 4);
            raw.Write(chunk, 0, count * 4);
            written += count;
        }
    }
    Console.WriteLine(JsonSerializer.Serialize(new
    {
        outcome = "PASS",
        source = Path.GetFileName(fullPath),
        sourceSha256 = Sha256(fullPath),
        sourcePcm = Path.GetFileName(rawPath),
        sourcePcmSha256 = Sha256(rawPath),
        sampleRate = 48_000,
        channels = 2,
        bitsPerSample = 16,
        frames,
        seconds,
        firstSequence,
        sequenceFormat = "PR28-compatible 24-bit frame index plus CRC-8 in stereo PCM16",
        analogMonitoring = "DO-NOT-MONITOR: full-range diagnostic sequence",
    }));
    return 0;
}

if (cliArgs.Contains("--generate-tone"))
{
    var wavPath = Option("--wav");
    if (wavPath is null || !int.TryParse(Option("--seconds"), out var seconds)) return Usage();
    var frequency = double.TryParse(Option("--frequency"), NumberStyles.Float, CultureInfo.InvariantCulture, out var parsedFrequency)
        ? parsedFrequency : 997.0;
    var amplitude = double.TryParse(Option("--amplitude"), NumberStyles.Float, CultureInfo.InvariantCulture, out var parsedAmplitude)
        ? parsedAmplitude : 0.1;
    return GenerateTone(wavPath, seconds, frequency, amplitude);
}

if (cliArgs.Contains("--analyze-tone"))
{
    var wavPath = Option("--wav");
    var frequency = double.TryParse(Option("--frequency"), NumberStyles.Float, CultureInfo.InvariantCulture, out var parsedFrequency)
        ? parsedFrequency : 997.0;
    var windowMs = int.TryParse(Option("--window-ms"), out var parsedWindowMs) ? parsedWindowMs : 20;
    var skipSeconds = double.TryParse(Option("--skip-seconds"), NumberStyles.Float, CultureInfo.InvariantCulture, out var parsedSkipSeconds)
        ? parsedSkipSeconds : 0.0;
    if (wavPath is null) return Usage();
    return AnalyzeTone(wavPath, frequency, windowMs, skipSeconds);
}

if (cliArgs.Contains("--hid-capture"))
{
    var productContains = Option("--product-contains");
    var outputPath = Option("--output");
    if (productContains is null || outputPath is null || !int.TryParse(Option("--seconds"), out var seconds))
        return Usage();
    return HidDiagnostics.Capture(productContains, seconds, outputPath);
}

if (cliArgs.Contains("--hid-window"))
{
    var logPath = Option("--log");
    var startUtc = Option("--start-utc");
    var endUtc = Option("--end-utc");
    if (logPath is null || startUtc is null || endUtc is null) return Usage();
    return HidDiagnostics.AnalyzeWindow(logPath, startUtc, endUtc);
}

if (cliArgs.Contains("--play"))
{
    var deviceId = Option("--device-id");
    var wavPath = Option("--wav");
    var readyPath = Option("--ready-file");
    var expectedName = Option("--expect-name") ?? "WiDAC UDP Source";
    var bufferMs = int.TryParse(Option("--buffer-ms"), out var parsedBuffer) ? parsedBuffer : 40;
    if (deviceId is null || wavPath is null || readyPath is null || bufferMs is < 3 or > 250)
        return Usage();

    using var enumerator = new MMDeviceEnumerator();
    MMDevice device;
    try
    {
        device = enumerator.GetDevice(deviceId);
    }
    catch (Exception ex) when (ex is ArgumentException or System.Runtime.InteropServices.COMException)
    {
        Console.Error.WriteLine(JsonSerializer.Serialize(new { outcome = "NOT-RUN", reason = "The exact render endpoint ID is unavailable.", error = ex.Message }));
        return 3;
    }
    using (device)
    {
        if (device.DataFlow != DataFlow.Render || device.State != DeviceState.Active ||
            !device.FriendlyName.Contains(expectedName, StringComparison.OrdinalIgnoreCase))
        {
            Console.Error.WriteLine(JsonSerializer.Serialize(new
            {
                outcome = "NOT-RUN",
                reason = "The selected endpoint is not the active WiDAC source render endpoint.",
                expectedName,
                selectedName = device.FriendlyName,
            }));
            return 3;
        }
        var path = Path.GetFullPath(wavPath);
        using var reader = new WaveFileReader(path);
        if (reader.WaveFormat.SampleRate != 48_000 || reader.WaveFormat.Channels != 2 ||
            reader.WaveFormat.BitsPerSample != 16 || reader.WaveFormat.Encoding != WaveFormatEncoding.Pcm)
        {
            Console.Error.WriteLine(JsonSerializer.Serialize(new { outcome = "NOT-RUN", reason = "Source WAV must be PCM16 stereo 48 kHz." }));
            return 3;
        }
        var requested = new WaveFormat(48_000, 16, 2);
        if (!device.AudioClient.IsFormatSupported(AudioClientShareMode.Exclusive, requested))
        {
            Console.Error.WriteLine(JsonSerializer.Serialize(new { outcome = "NOT-RUN", reason = "The selected endpoint does not accept exclusive PCM16 stereo 48 kHz." }));
            return 3;
        }
        using var output = new WasapiOut(device, AudioClientShareMode.Exclusive, useEventSync: true, latency: bufferMs);
        using var stopped = new ManualResetEventSlim(false);
        Exception? playbackError = null;
        output.PlaybackStopped += (_, e) =>
        {
            playbackError = e.Exception;
            stopped.Set();
        };
        output.Init(reader);
        File.WriteAllText(Path.GetFullPath(readyPath), JsonSerializer.Serialize(new
        {
            state = "playing",
            endpointName = device.FriendlyName,
            endpointIdOmitted = true,
            waveFormat = reader.WaveFormat.ToString(),
            bufferMs,
        }));
        var started = DateTimeOffset.UtcNow;
        output.Play();
        stopped.Wait();
        var receipt = new
        {
            outcome = playbackError is null ? "PASS" : "FAIL",
            source = Path.GetFileName(path),
            sourceSha256 = Sha256(path),
            sourceFrames = reader.Length / reader.WaveFormat.BlockAlign,
            endpointName = device.FriendlyName,
            endpointIdOmitted = true,
            mode = "WASAPI exclusive",
            negotiatedFormat = reader.WaveFormat.ToString(),
            bufferMs,
            startedUtc = started,
            stoppedUtc = DateTimeOffset.UtcNow,
            errorType = playbackError?.GetType().Name,
            error = playbackError?.Message,
        };
        Console.WriteLine(JsonSerializer.Serialize(receipt));
        return playbackError is null ? 0 : 4;
    }
}

return Usage();

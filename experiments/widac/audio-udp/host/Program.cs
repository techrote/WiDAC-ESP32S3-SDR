using System.Buffers.Binary;
using System.Globalization;
using System.Security.Cryptography;
using System.Text.Json;
using NAudio.CoreAudioApi;
using NAudio.Wave;

static int Usage()
{
    Console.Error.WriteLine("WiDACHost --list | --hid-list | --hid-self-check | --hid-capture --product-contains TEXT --seconds N --output PATH | --hid-feature-probe --product-contains TEXT --seconds N --interval-ms N --output PATH [--pnp-instance-id ID] [--pseudonym-salt 64_HEX] [--audio-diagnostics] [--usb-transport-diagnostics] [--underflow-trace] | --hid-window --log PATH --start-utc ISO8601 --end-utc ISO8601 | --generate --wav PATH --seconds N [--first-sequence N] | --generate-tone --wav PATH --seconds N [--frequency Hz] [--frequency-end Hz] [--amplitude 0..0.5] | --analyze-tone --wav PATH [--frequency Hz] [--window-ms N] [--skip-seconds N] | --play --device-id ID --wav PATH --ready-file PATH [--buffer-ms N]");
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

static int GenerateTone(string wavPath, int seconds, double frequency, double amplitude, double? frequencyEnd)
{
    if (seconds is < 1 or > 3600 || frequency is < 20 or > 10_000 ||
        (frequencyEnd is < 20 or > 10_000) ||
        amplitude is < 0.005 or > 0.5 || double.IsNaN(frequency) || double.IsNaN(amplitude) ||
        (frequencyEnd.HasValue && double.IsNaN(frequencyEnd.Value)))
        return 2;
    var endFrequency = frequencyEnd ?? frequency;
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
                var timeSeconds = (written + i) / 48_000.0;
                var phaseCycles = frequency * timeSeconds +
                    0.5 * (endFrequency - frequency) * timeSeconds * timeSeconds / seconds;
                var sample = (short)Math.Round(amplitude * short.MaxValue *
                    Math.Sin(2.0 * Math.PI * phaseCycles));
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
        frequencyEndHz = endFrequency,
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
    const int toneWindowMs = 250;
    const int toneWindowFrames = 48 * toneWindowMs;
    const double frequencySearchHalfWidthHz = 2.0;
    const double frequencySearchStepHz = 0.1;
    var searchMinimumHz = Math.Max(20.0, frequency - frequencySearchHalfWidthHz);
    var searchMaximumHz = Math.Min(10_000.0, frequency + frequencySearchHalfWidthHz);
    var frequencyCandidates = Enumerable.Range(0,
        (int)Math.Round((searchMaximumHz - searchMinimumHz) / frequencySearchStepHz) + 1)
        .Select(index => searchMinimumHz + index * frequencySearchStepHz).ToArray();
    var toneCosineTables = new double[frequencyCandidates.Length][];
    var toneSineTables = new double[frequencyCandidates.Length][];
    var toneCosineSquareSums = new double[frequencyCandidates.Length];
    var toneSineSquareSums = new double[frequencyCandidates.Length];
    var toneCosineSineSums = new double[frequencyCandidates.Length];
    for (var candidate = 0; candidate < frequencyCandidates.Length; candidate++)
    {
        var cosine = new double[toneWindowFrames];
        var sine = new double[toneWindowFrames];
        var omega = 2.0 * Math.PI * frequencyCandidates[candidate] / 48_000.0;
        var cosineDelta = Math.Cos(omega);
        var sineDelta = Math.Sin(omega);
        var currentCosine = 1.0;
        var currentSine = 0.0;
        for (var frame = 0; frame < toneWindowFrames; frame++)
        {
            cosine[frame] = currentCosine;
            sine[frame] = currentSine;
            toneCosineSquareSums[candidate] += currentCosine * currentCosine;
            toneSineSquareSums[candidate] += currentSine * currentSine;
            toneCosineSineSums[candidate] += currentCosine * currentSine;
            var nextCosine = currentCosine * cosineDelta - currentSine * sineDelta;
            currentSine = currentSine * cosineDelta + currentCosine * sineDelta;
            currentCosine = nextCosine;
        }
        toneCosineTables[candidate] = cosine;
        toneSineTables[candidate] = sine;
    }

    var windowFrames = 48 * windowMs;
    var windows = new List<double>((int)((expectedFrames + windowFrames - 1) / windowFrames));
    var windowStartFrames = new List<long>((int)((expectedFrames + windowFrames - 1) / windowFrames));
    var windowFrameCounts = new List<int>((int)((expectedFrames + windowFrames - 1) / windowFrames));
    var toneWindows = new List<double>((int)((expectedFrames + toneWindowFrames - 1) / toneWindowFrames));
    var toneFrequencyEstimates = new List<double>((int)((expectedFrames + toneWindowFrames - 1) / toneWindowFrames));
    var toneFrequencyWindowFrames = new List<(long StartFrame, int FrameCount, double FrequencyHz)>(
        (int)((expectedFrames + toneWindowFrames - 1) / toneWindowFrames));
    var toneLeftSamples = new short[toneWindowFrames];
    var toneRightSamples = new short[toneWindowFrames];
    const int firstCaptureProbeFrames = 960;
    const int startupSliceFrames = 480;
    const int startupCaptureProbeFrames = 1440;
    var firstCaptureLeftSamples = new short[startupCaptureProbeFrames];
    var firstCaptureRightSamples = new short[startupCaptureProbeFrames];
    (double Rms, double RequestedToneRms, int MaximumAbsoluteSample) MeasureFirstProbe(int offset, int frames)
    {
        if (frames <= 0) return (0, 0, 0);
        double leftSquares = 0, rightSquares = 0;
        double cosineSquareSum = 0, sineSquareSum = 0, cosineSineSum = 0;
        double leftReal = 0, leftImaginary = 0, rightReal = 0, rightImaginary = 0;
        var maximumAbsoluteSample = 0;
        var omega = 2.0 * Math.PI * frequency / 48_000.0;
        var cosineDelta = Math.Cos(omega);
        var sineDelta = Math.Sin(omega);
        var phase = omega * offset;
        var cosine = Math.Cos(phase);
        var sine = Math.Sin(phase);
        for (var index = 0; index < frames; index++)
        {
            var left = (double)firstCaptureLeftSamples[offset + index];
            var right = (double)firstCaptureRightSamples[offset + index];
            maximumAbsoluteSample = Math.Max(maximumAbsoluteSample, Math.Max(Math.Abs((int)left), Math.Abs((int)right)));
            leftSquares += left * left;
            rightSquares += right * right;
            leftReal += left * cosine;
            leftImaginary += left * sine;
            rightReal += right * cosine;
            rightImaginary += right * sine;
            cosineSquareSum += cosine * cosine;
            sineSquareSum += sine * sine;
            cosineSineSum += cosine * sine;
            var nextCosine = cosine * cosineDelta - sine * sineDelta;
            sine = sine * cosineDelta + cosine * sineDelta;
            cosine = nextCosine;
        }
        var determinant = cosineSquareSum * sineSquareSum - cosineSineSum * cosineSineSum;
        double leftTone = 0, rightTone = 0;
        if (determinant > 0)
        {
            var leftCosine = (leftReal * sineSquareSum - leftImaginary * cosineSineSum) / determinant;
            var leftSine = (leftImaginary * cosineSquareSum - leftReal * cosineSineSum) / determinant;
            var rightCosine = (rightReal * sineSquareSum - rightImaginary * cosineSineSum) / determinant;
            var rightSine = (rightImaginary * cosineSquareSum - rightReal * cosineSineSum) / determinant;
            leftTone = Math.Sqrt((leftCosine * leftCosine + leftSine * leftSine) / 2.0);
            rightTone = Math.Sqrt((rightCosine * rightCosine + rightSine * rightSine) / 2.0);
        }
        return (
            Math.Sqrt((leftSquares + rightSquares) / (2.0 * frames)),
            Math.Sqrt((leftTone * leftTone + rightTone * rightTone) / 2.0),
            maximumAbsoluteSample);
    }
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
    void FinishToneWindow()
    {
        if (toneFramesInWindow == 0) return;
        var toneWindowRms = 0.0;
        var estimatedFrequency = frequency;
        for (var candidate = 0; candidate < frequencyCandidates.Length; candidate++)
        {
            var cosine = toneCosineTables[candidate];
            var sine = toneSineTables[candidate];
            double leftReal = 0, leftImaginary = 0, rightReal = 0, rightImaginary = 0;
            var cosineSquareSum = toneCosineSquareSums[candidate];
            var sineSquareSum = toneSineSquareSums[candidate];
            var cosineSineSum = toneCosineSineSums[candidate];
            if (toneFramesInWindow != toneWindowFrames)
            {
                cosineSquareSum = 0;
                sineSquareSum = 0;
                cosineSineSum = 0;
            }
            for (var frame = 0; frame < toneFramesInWindow; frame++)
            {
                var left = toneLeftSamples[frame];
                var right = toneRightSamples[frame];
                leftReal += left * cosine[frame];
                leftImaginary += left * sine[frame];
                rightReal += right * cosine[frame];
                rightImaginary += right * sine[frame];
                if (toneFramesInWindow != toneWindowFrames)
                {
                    cosineSquareSum += cosine[frame] * cosine[frame];
                    sineSquareSum += sine[frame] * sine[frame];
                    cosineSineSum += cosine[frame] * sine[frame];
                }
            }
            var determinant = cosineSquareSum * sineSquareSum - cosineSineSum * cosineSineSum;
            if (determinant <= 0) continue;
            var leftCosine = (leftReal * sineSquareSum - leftImaginary * cosineSineSum) / determinant;
            var leftSine = (leftImaginary * cosineSquareSum - leftReal * cosineSineSum) / determinant;
            var rightCosine = (rightReal * sineSquareSum - rightImaginary * cosineSineSum) / determinant;
            var rightSine = (rightImaginary * cosineSquareSum - rightReal * cosineSineSum) / determinant;
            var leftTone = Math.Sqrt((leftCosine * leftCosine + leftSine * leftSine) / 2.0);
            var rightTone = Math.Sqrt((rightCosine * rightCosine + rightSine * rightSine) / 2.0);
            var candidateRms = Math.Sqrt((leftTone * leftTone + rightTone * rightTone) / 2.0);
            if (candidateRms > toneWindowRms)
            {
                toneWindowRms = candidateRms;
                estimatedFrequency = frequencyCandidates[candidate];
            }
        }
        toneWindows.Add(toneWindowRms);
        toneFrequencyEstimates.Add(estimatedFrequency);
        toneFrequencyWindowFrames.Add((capturedFrames - toneFramesInWindow, toneFramesInWindow, estimatedFrequency));
        weightedToneSquares += toneWindowRms * toneWindowRms * toneFramesInWindow;
        toneFramesMeasured += toneFramesInWindow;
        toneFramesInWindow = 0;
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
            var left = BinaryPrimitives.ReadInt16LittleEndian(buffer.AsSpan(offset));
            var right = BinaryPrimitives.ReadInt16LittleEndian(buffer.AsSpan(offset + 2));
            if (capturedFrames <= startupCaptureProbeFrames)
            {
                firstCaptureLeftSamples[(int)capturedFrames - 1] = left;
                firstCaptureRightSamples[(int)capturedFrames - 1] = right;
            }
            if (capturedFrames <= skipFrames) continue;
            var l = (double)left;
            var r = (double)right;
            totalSquares += l * l + r * r;
            windowSquares += l * l + r * r;
            framesInWindow++;
            if (Math.Abs((int)left) >= 32760 || Math.Abs((int)right) >= 32760) clipped++;

            toneLeftSamples[toneFramesInWindow] = left;
            toneRightSamples[toneFramesInWindow] = right;
            analyzedFrames++;
            toneFramesInWindow++;
            if (toneFramesInWindow == toneWindowFrames)
                FinishToneWindow();
            if (framesInWindow == windowFrames)
            {
                windows.Add(Math.Sqrt(windowSquares / (2.0 * framesInWindow)));
                windowStartFrames.Add(capturedFrames - framesInWindow);
                windowFrameCounts.Add(framesInWindow);
                windowSquares = 0;
                framesInWindow = 0;
            }
        }
    }
    if (framesInWindow > 0)
    {
        windows.Add(Math.Sqrt(windowSquares / (2.0 * framesInWindow)));
        windowStartFrames.Add(capturedFrames - framesInWindow);
        windowFrameCounts.Add(framesInWindow);
    }
    FinishToneWindow();

    var totalRms = analyzedFrames == 0 ? 0 : Math.Sqrt(totalSquares / (2.0 * analyzedFrames));
    var toneRms = toneFramesMeasured == 0 ? 0 : Math.Sqrt(weightedToneSquares / toneFramesMeasured);
    var sortedWindows = windows.Order().ToArray();
    var medianWindowRms = sortedWindows.Length == 0 ? 0 : sortedWindows[sortedWindows.Length / 2];
    var minimumWindowRms = sortedWindows.Length == 0 ? 0 : sortedWindows[0];
    var attenuatedWindows = windows.Count(v => medianWindowRms > 0 && v < medianWindowRms * 0.92);
    var attenuatedWindowRuns = new List<object>();
    for (var index = 0; index < windows.Count;)
    {
        if (medianWindowRms <= 0 || windows[index] >= medianWindowRms * 0.92)
        {
            index++;
            continue;
        }

        var first = index;
        var minimumRunRms = windows[index];
        while (index < windows.Count && windows[index] < medianWindowRms * 0.92)
        {
            minimumRunRms = Math.Min(minimumRunRms, windows[index]);
            index++;
        }
        var last = index - 1;
        var startFrame = windowStartFrames[first];
        var endFrameExclusive = windowStartFrames[last] + windowFrameCounts[last];
        attenuatedWindowRuns.Add(new
        {
            startFrame,
            endFrameExclusive,
            startSeconds = startFrame / 48_000.0,
            endSeconds = endFrameExclusive / 48_000.0,
            windowCount = index - first,
            minimumRms = minimumRunRms,
        });
    }
    var sortedToneWindows = toneWindows.Order().ToArray();
    var medianToneWindowRms = sortedToneWindows.Length == 0 ? 0 : sortedToneWindows[sortedToneWindows.Length / 2];
    var minimumToneWindowRms = sortedToneWindows.Length == 0 ? 0 : sortedToneWindows[0];
    var attenuatedToneWindows = toneWindows.Count(v => medianToneWindowRms > 0 && v < medianToneWindowRms * 0.92);
    var sortedFrequencyEstimates = toneFrequencyEstimates.Order().ToArray();
    var medianEstimatedFrequencyHz = sortedFrequencyEstimates.Length == 0 ? 0 : sortedFrequencyEstimates[sortedFrequencyEstimates.Length / 2];
    const double maximumMedianFrequencyOffsetHz = 1.5;
    var medianFrequencyOffsetHz = Math.Abs(medianEstimatedFrequencyHz - frequency);
    var toneFrequencyWindowOutliers = toneFrequencyWindowFrames
        .Select((window, index) => (window, index, offset: Math.Abs(window.FrequencyHz - medianEstimatedFrequencyHz)))
        .Where(item => item.offset > maximumMedianFrequencyOffsetHz)
        .ToArray();
    var toneFrequencyWindowOutlierRuns = new List<object>();
    for (var index = 0; index < toneFrequencyWindowFrames.Count;)
    {
        if (Math.Abs(toneFrequencyWindowFrames[index].FrequencyHz - medianEstimatedFrequencyHz) <= maximumMedianFrequencyOffsetHz)
        {
            index++;
            continue;
        }

        var first = index;
        var maximumOffset = 0.0;
        while (index < toneFrequencyWindowFrames.Count &&
               Math.Abs(toneFrequencyWindowFrames[index].FrequencyHz - medianEstimatedFrequencyHz) > maximumMedianFrequencyOffsetHz)
        {
            maximumOffset = Math.Max(maximumOffset,
                Math.Abs(toneFrequencyWindowFrames[index].FrequencyHz - medianEstimatedFrequencyHz));
            index++;
        }
        var startFrame = toneFrequencyWindowFrames[first].StartFrame;
        var last = toneFrequencyWindowFrames[index - 1];
        toneFrequencyWindowOutlierRuns.Add(new
        {
            startFrame,
            endFrameExclusive = last.StartFrame + last.FrameCount,
            startSeconds = startFrame / 48_000.0,
            endSeconds = (last.StartFrame + last.FrameCount) / 48_000.0,
            windowCount = index - first,
            maximumOffsetFromMedianHz = maximumOffset,
        });
    }
    var toneRatio = totalRms == 0 ? 0 : toneRms / totalRms;
    var firstCaptureFrames = (int)Math.Min(capturedFrames, firstCaptureProbeFrames);
    var firstCaptureMetrics = MeasureFirstProbe(0, firstCaptureFrames);
    var firstCapturedWindowFrames = Math.Min(firstCaptureFrames, startupSliceFrames);
    var firstCapturedWindowMetrics = MeasureFirstProbe(0, firstCapturedWindowFrames);
    var secondCapturedWindowFrames = Math.Min(startupSliceFrames,
        Math.Max(0, firstCaptureFrames - startupSliceFrames));
    var secondCapturedWindowMetrics = MeasureFirstProbe(startupSliceFrames, secondCapturedWindowFrames);
    var startupCaptureFrames = (int)Math.Min(capturedFrames, startupCaptureProbeFrames);
    var thirdCapturedWindowFrames = Math.Min(startupSliceFrames,
        Math.Max(0, startupCaptureFrames - (2 * startupSliceFrames)));
    var thirdCapturedWindowMetrics = MeasureFirstProbe(2 * startupSliceFrames, thirdCapturedWindowFrames);
    var pass = analyzedFrames >= 48_000 && toneRms >= 50 && toneRatio >= 0.8 && clipped == 0 &&
        attenuatedWindows == 0 && medianFrequencyOffsetHz <= maximumMedianFrequencyOffsetHz;
    var report = new
    {
        schema = "widac-tone-analysis-v2",
        evidenceClass = "HOST-ANALYSIS",
        outcome = pass ? "PASS" : "FAIL",
        sampleRate = 48_000,
        channels = 2,
        capturedFrames,
        analyzedFrames,
        skippedFrames = skipFrames,
        durationSeconds = capturedFrames / 48_000.0,
        firstCaptureProbeFrames,
        firstCaptureProbeMilliseconds = firstCaptureProbeFrames / 48.0,
        firstCaptureFrames,
        firstCaptureWindowRms = firstCaptureMetrics.Rms,
        firstCaptureRequestedToneRms = firstCaptureMetrics.RequestedToneRms,
        startupCaptureProbeFrames,
        startupCaptureProbeMilliseconds = startupCaptureProbeFrames / 48.0,
        startupCaptureFrames,
        firstCapturedWindowFrames,
        firstCapturedWindowRms = firstCapturedWindowMetrics.Rms,
        firstCapturedWindowRequestedToneRms = firstCapturedWindowMetrics.RequestedToneRms,
        firstCapturedWindowMaximumAbsoluteSample = firstCapturedWindowMetrics.MaximumAbsoluteSample,
        secondCapturedWindowFrames,
        secondCapturedWindowRms = secondCapturedWindowMetrics.Rms,
        secondCapturedWindowRequestedToneRms = secondCapturedWindowMetrics.RequestedToneRms,
        secondCapturedWindowMaximumAbsoluteSample = secondCapturedWindowMetrics.MaximumAbsoluteSample,
        thirdCapturedWindowFrames,
        thirdCapturedWindowRms = thirdCapturedWindowMetrics.Rms,
        thirdCapturedWindowRequestedToneRms = thirdCapturedWindowMetrics.RequestedToneRms,
        thirdCapturedWindowMaximumAbsoluteSample = thirdCapturedWindowMetrics.MaximumAbsoluteSample,
        analyzedDurationSeconds = analyzedFrames / 48_000.0,
        frequencyHz = frequency,
        totalRms,
        toneRms,
        toneToTotalRmsRatio = toneRatio,
        toneWindowMs = toneWindowMs,
        medianToneWindowRms,
        minimumToneWindowRms,
        attenuatedToneWindows,
        frequencySearchHalfWidthHz,
        frequencySearchStepHz,
        minimumEstimatedFrequencyHz = sortedFrequencyEstimates.Length == 0 ? 0 : sortedFrequencyEstimates[0],
        medianEstimatedFrequencyHz,
        maximumEstimatedFrequencyHz = sortedFrequencyEstimates.Length == 0 ? 0 : sortedFrequencyEstimates[^1],
        medianFrequencyOffsetHz,
        maximumMedianFrequencyOffsetHz,
        toneFrequencyWindowOutlierThresholdHz = maximumMedianFrequencyOffsetHz,
        toneFrequencyWindowOutlierCount = toneFrequencyWindowOutliers.Length,
        toneFrequencyWindowOutlierRuns,
        toneFrequencyWindows = toneFrequencyWindowFrames.Select((window, index) => new
        {
            windowNumber = index + 1,
            startFrame = window.StartFrame,
            endFrameExclusive = window.StartFrame + window.FrameCount,
            startSeconds = window.StartFrame / 48_000.0,
            endSeconds = (window.StartFrame + window.FrameCount) / 48_000.0,
            frameCount = window.FrameCount,
            estimatedFrequencyHz = window.FrequencyHz,
            offsetFromMedianHz = Math.Abs(window.FrequencyHz - medianEstimatedFrequencyHz),
        }),
        medianWindowRms,
        minimumWindowRms,
        windowMs,
        attenuatedWindows,
        attenuatedWindowRuns,
        clippingSamples = clipped,
        recordingSha256 = Sha256(Path.GetFullPath(wavPath)),
        criteria = "After the declared startup exclusion: at least one second, requested-tone energy and pitch estimated independently in 250 ms windows with local frequency search, no clipped samples, and no 20 ms RMS window below 92% of its median. The minimum 250 ms frequency-locked projection is diagnostic only because within-window clock-rate variation can reduce a fixed-frequency projection without reducing signal level; its count remains reported. The full recording remains retained and host continuity is checked separately. This does not prove bit identity.",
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
    double? frequencyEnd = null;
    if (Option("--frequency-end") is { } frequencyEndText)
    {
        if (!double.TryParse(frequencyEndText, NumberStyles.Float, CultureInfo.InvariantCulture, out var parsedFrequencyEnd))
            return Usage();
        frequencyEnd = parsedFrequencyEnd;
    }
    return GenerateTone(wavPath, seconds, frequency, amplitude, frequencyEnd);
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
    var pnpInstanceId = Option("--pnp-instance-id");
    if (productContains is null || outputPath is null || !int.TryParse(Option("--seconds"), out var seconds))
        return Usage();
    return HidDiagnostics.Capture(productContains, seconds, outputPath, pnpInstanceId);
}

if (cliArgs.Contains("--hid-feature-probe"))
{
    var productContains = Option("--product-contains");
    var outputPath = Option("--output");
    var pnpInstanceId = Option("--pnp-instance-id");
    var pseudonymSalt = Option("--pseudonym-salt");
    if (productContains is null || outputPath is null ||
        !int.TryParse(Option("--seconds"), out var seconds) ||
        !int.TryParse(Option("--interval-ms"), out var intervalMilliseconds)) return Usage();
    return HidDiagnostics.ProbeFeature(productContains, seconds, intervalMilliseconds, outputPath,
        pnpInstanceId, pseudonymSalt, cliArgs.Contains("--audio-diagnostics"),
        cliArgs.Contains("--usb-transport-diagnostics"), cliArgs.Contains("--underflow-trace"));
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

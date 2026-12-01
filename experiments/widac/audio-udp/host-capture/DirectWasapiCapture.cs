using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text.Json;
using NAudio.CoreAudioApi;
using NAudio.CoreAudioApi.Interfaces;
using NAudio.Wave;

internal static class DirectWasapiCapture
{
    private const int BufferSizeNotAligned = unchecked((int)0x88890019);
    private const int BufferError = unchecked((int)0x88890018);
    private const int IAudioClient2SetClientPropertiesVtableSlot = 16;
    private const long ReferenceTimeUnitsPerSecond = 10_000_000;
    private const long MaximumInMemoryCaptureBytes = 512L * 1024 * 1024;
    private static readonly long[] HistogramUpperBoundsMicroseconds = [10, 25, 50, 100, 250, 500, 1_000, 2_500, 5_000, 10_000];

    private sealed record DevicePositionGap(long PacketNumber, long ExpectedPosition, long ActualPosition,
        long DifferenceFrames, long QpcPosition, int PacketFrames, string Flags);
    private sealed record PacketFlagEvent(long PacketNumber, long DevicePosition, long QpcPosition,
        int PacketFrames, string Flags, long HostElapsedMicroseconds);

    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    private delegate int SetClientPropertiesNative(IntPtr audioClient2, IntPtr properties);

    [ComImport]
    [Guid("D666063F-1587-4E43-81F1-B948E807363F")]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface INativeMmDevice
    {
        [PreserveSig]
        int Activate(ref Guid interfaceId, uint classContext, IntPtr activationParameters,
            [MarshalAs(UnmanagedType.IUnknown)] out object activatedInterface);

        [PreserveSig]
        int OpenPropertyStore(uint accessMode, out IntPtr propertyStore);

        [PreserveSig]
        int GetId(out IntPtr id);

        [PreserveSig]
        int GetState(out uint state);
    }

    public static int Run(string endpointId, string endpointName, WaveFormat format, AudioClientShareMode shareMode,
        bool rawSharedMode, bool applySharedClientProperties, int bufferMilliseconds,
        int seconds, string outputPath, bool strictContinuity, bool sequenceOracle)
    {
        var exitCode = 4;
        Exception? threadFailure = null;
        var thread = new Thread(() =>
        {
            try
            {
                exitCode = RunMta(endpointId, endpointName, format, shareMode, rawSharedMode, applySharedClientProperties,
                    bufferMilliseconds, seconds,
                    outputPath, strictContinuity, sequenceOracle);
            }
            catch (Exception exception)
            {
                threadFailure = exception;
            }
        })
        {
            IsBackground = true,
            Name = $"Direct WASAPI {shareMode} capture (MTA)",
        };
        thread.SetApartmentState(ApartmentState.MTA);
        thread.Start();
        thread.Join();
        if (threadFailure is null)
            return exitCode;

        Console.Error.WriteLine($"Direct WASAPI worker failed: {threadFailure.GetType().Name}: {threadFailure.Message}");
        return 4;
    }

    private static int RunMta(string endpointId, string endpointName, WaveFormat format, AudioClientShareMode shareMode,
        bool rawSharedMode, bool applySharedClientProperties, int bufferMilliseconds,
        int seconds, string outputPath, bool strictContinuity, bool sequenceOracle)
    {
        var fullOutputPath = Path.GetFullPath(outputPath);
        Directory.CreateDirectory(Path.GetDirectoryName(fullOutputPath)!);

        var captureCapacityLong = checked((long)(seconds + 2) * format.AverageBytesPerSecond);
        if (captureCapacityLong > MaximumInMemoryCaptureBytes)
        {
            Console.Error.WriteLine(JsonSerializer.Serialize(new
            {
                outcome = "NOT-RUN",
                strictContinuity,
                reason = "Requested capture exceeds the bounded in-memory evidence capacity.",
                requestedBytes = captureCapacityLong,
                maximumBytes = MaximumInMemoryCaptureBytes,
            }));
            return 4;
        }
        var captureStorage = new byte[checked((int)captureCapacityLong)];
        var serviceTimeHistogram = new long[HistogramUpperBoundsMicroseconds.Length + 1];
        var packetArrivalHistogram = new long[HistogramUpperBoundsMicroseconds.Length + 1];
        var devicePositionGapDetails = new List<DevicePositionGap>(100);
        var dataDiscontinuityEvents = new List<PacketFlagEvent>(100);

        long bytesWritten = 0;
        long packetCount = 0;
        long silentPacketCount = 0;
        long discontinuityPacketCount = 0;
        long timestampErrorPacketCount = 0;
        long devicePositionDiscontinuityCount = 0;
        long devicePositionGapFrames = 0;
        long devicePositionOverlapFrames = 0;
        long zeroFrameDrainEndCount = 0;
        long bufferErrorCount = 0;
        long eventTimeoutCount = 0;
        long callbackDeadlineMissCount = 0;
        long maxServiceMicroseconds = 0;
        long maxPacketArrivalMicroseconds = 0;
        long? expectedDevicePosition = null;
        long? firstDevicePosition = null;
        long? lastDevicePositionEnd = null;
        long? firstQpcPosition = null;
        long? lastQpcPosition = null;
        long? previousQpcPosition = null;
        int? bufferFrames = null;
        long? defaultPeriodTicks = null;
        long? minimumPeriodTicks = null;
        long? requestedPeriodTicks = null;
        long? initializedPeriodTicks = null;
        string? errorType = null;
        string? error = null;
        int? errorHResult = null;
        var initializationStage = "client_create";
        var clientPropertiesSet = false;
        DateTimeOffset? streamStartedAt = null;
        DateTimeOffset? streamStoppedAt = null;
        long? streamStartedTimestamp = null;
        var startedAt = DateTimeOffset.UtcNow;
        var stopwatch = Stopwatch.StartNew();
        var mmcssTaskIndex = 0u;
        var mmcssHandle = AvSetMmThreadCharacteristicsW("Pro Audio", ref mmcssTaskIndex);
        var mmcssRegistered = mmcssHandle != IntPtr.Zero;

        using var enumerator = new MMDeviceEnumerator();
        using var endpoint = enumerator.GetDevice(endpointId);
        AudioClient? client = null;
        IAudioClient2? extendedClient = null;
        EventWaitHandle? readyEvent = null;
        AudioCaptureClient? captureClient = null;
        var streamStarted = false;
        try
        {
            if (shareMode == AudioClientShareMode.Shared && applySharedClientProperties)
                client = ActivateAudioClient2(endpoint, out extendedClient);
            else
                client = endpoint.AudioClient;
            initializationStage = "query_device_periods";
            defaultPeriodTicks = client.DefaultDevicePeriod;
            minimumPeriodTicks = client.MinimumDevicePeriod;
            if (shareMode == AudioClientShareMode.Exclusive)
            {
                var requestedPeriod = checked(bufferMilliseconds * 10_000L);
                requestedPeriodTicks = requestedPeriod;
                initializedPeriodTicks = requestedPeriod;
                try
                {
                    client.Initialize(shareMode, AudioClientStreamFlags.EventCallback,
                        requestedPeriod, requestedPeriod, format, Guid.Empty);
                }
                catch (COMException exception) when (exception.HResult == BufferSizeNotAligned)
                {
                    var alignedFrames = client.BufferSize;
                    client.Dispose();
                    client = endpoint.AudioClient;
                    initializedPeriodTicks = checked((long)Math.Round(
                        alignedFrames * (double)ReferenceTimeUnitsPerSecond / format.SampleRate,
                        MidpointRounding.AwayFromZero));
                    client.Initialize(shareMode, AudioClientStreamFlags.EventCallback,
                        initializedPeriodTicks.Value, initializedPeriodTicks.Value, format, Guid.Empty);
                }
            }
            else
            {
                requestedPeriodTicks = null;
                initializedPeriodTicks = null;
                if (applySharedClientProperties)
                {
                    initializationStage = "set_client_properties";
                    SetAudioClientProperties(extendedClient!, rawSharedMode ? AudioClientStreamOptions.Raw : AudioClientStreamOptions.None);
                    clientPropertiesSet = true;
                }
                initializationStage = "initialize_shared";
                client.Initialize(shareMode, AudioClientStreamFlags.EventCallback,
                    0, 0, format, Guid.Empty);
            }

            initializationStage = "get_buffer_size";
            bufferFrames = client.BufferSize;
            readyEvent = new EventWaitHandle(false, EventResetMode.AutoReset);
            client.SetEventHandle(readyEvent.SafeWaitHandle.DangerousGetHandle());
            captureClient = client.AudioCaptureClient;
            initializationStage = "start_stream";
            client.Start();
            streamStarted = true;
            initializationStage = "capture";
            streamStartedAt = DateTimeOffset.UtcNow;
            streamStartedTimestamp = Stopwatch.GetTimestamp();

            var deadline = Stopwatch.GetTimestamp() + (long)(seconds * (double)Stopwatch.Frequency);
            var waitMilliseconds = Math.Clamp(bufferMilliseconds * 3, 3, 500);
            while (Stopwatch.GetTimestamp() < deadline)
            {
                if (!readyEvent.WaitOne(waitMilliseconds))
                    eventTimeoutCount++;

                while (true)
                {
                    if (shareMode == AudioClientShareMode.Shared && captureClient.GetNextPacketSize() == 0)
                    {
                        zeroFrameDrainEndCount++;
                        break;
                    }

                    var serviceStart = Stopwatch.GetTimestamp();
                    IntPtr data;
                    int frames;
                    AudioClientBufferFlags flags;
                    long devicePosition;
                    long qpcPosition;
                    try
                    {
                        data = captureClient.GetBuffer(out frames, out flags, out devicePosition, out qpcPosition);
                    }
                    catch (COMException exception) when (exception.HResult == BufferError)
                    {
                        bufferErrorCount++;
                        break;
                    }

                    if (frames == 0)
                    {
                        zeroFrameDrainEndCount++;
                        break;
                    }
                    if (frames < 0)
                        throw new InvalidDataException($"WASAPI returned invalid packet frame count {frames}.");

                    try
                    {
                        var byteCount = checked(frames * format.BlockAlign);
                        if (byteCount > captureStorage.Length - bytesWritten)
                            throw new InvalidDataException("Bounded capture evidence buffer filled before the capture stopped.");

                        if ((flags & AudioClientBufferFlags.Silent) != 0)
                        {
                            Array.Clear(captureStorage, checked((int)bytesWritten), byteCount);
                            silentPacketCount++;
                        }
                        else if (byteCount > 0)
                        {
                            Marshal.Copy(data, captureStorage, checked((int)bytesWritten), byteCount);
                        }

                        if ((flags & AudioClientBufferFlags.DataDiscontinuity) != 0)
                        {
                            discontinuityPacketCount++;
                            if (dataDiscontinuityEvents.Count < 100 && streamStartedTimestamp.HasValue)
                            {
                                var eventTimestamp = Stopwatch.GetTimestamp();
                                var elapsedMicroseconds = Math.Max(0, (long)Math.Round(
                                    (eventTimestamp - streamStartedTimestamp.Value) * 1_000_000.0 / Stopwatch.Frequency));
                                dataDiscontinuityEvents.Add(new PacketFlagEvent(packetCount + 1, devicePosition,
                                    qpcPosition, frames, flags.ToString(), elapsedMicroseconds));
                            }
                        }
                        if ((flags & AudioClientBufferFlags.TimestampError) != 0)
                            timestampErrorPacketCount++;

                        if ((flags & AudioClientBufferFlags.TimestampError) == 0)
                        {
                            firstDevicePosition ??= devicePosition;
                            if (expectedDevicePosition.HasValue && devicePosition != expectedDevicePosition.Value)
                            {
                                var differenceFrames = devicePosition - expectedDevicePosition.Value;
                                devicePositionDiscontinuityCount++;
                                if (differenceFrames > 0) devicePositionGapFrames += differenceFrames;
                                else devicePositionOverlapFrames += -differenceFrames;
                                if (devicePositionGapDetails.Count < 100)
                                {
                                    devicePositionGapDetails.Add(new DevicePositionGap(packetCount + 1,
                                        expectedDevicePosition.Value, devicePosition, differenceFrames,
                                        qpcPosition, frames, flags.ToString()));
                                }
                            }
                            expectedDevicePosition = devicePosition + frames;
                            lastDevicePositionEnd = expectedDevicePosition;
                        }

                        if (qpcPosition > 0)
                        {
                            firstQpcPosition ??= qpcPosition;
                            if (previousQpcPosition is > 0 && qpcPosition >= previousQpcPosition.Value)
                            {
                                var intervalMicroseconds = (qpcPosition - previousQpcPosition.Value) / 10;
                                RecordHistogram(packetArrivalHistogram, intervalMicroseconds);
                                maxPacketArrivalMicroseconds = Math.Max(maxPacketArrivalMicroseconds, intervalMicroseconds);
                            }
                            previousQpcPosition = qpcPosition;
                            lastQpcPosition = qpcPosition;
                        }
                        bytesWritten += byteCount;
                        packetCount++;
                    }
                    finally
                    {
                        captureClient.ReleaseBuffer(frames);
                    }

                    var serviceTicks = Stopwatch.GetTimestamp() - serviceStart;
                    var serviceMicroseconds = Math.Max(0, (long)Math.Round(serviceTicks * 1_000_000.0 / Stopwatch.Frequency));
                    RecordHistogram(serviceTimeHistogram, serviceMicroseconds);
                    maxServiceMicroseconds = Math.Max(maxServiceMicroseconds, serviceMicroseconds);
                    if (serviceTicks * (long)format.SampleRate > (long)frames * Stopwatch.Frequency)
                        callbackDeadlineMissCount++;
                }
            }
        }
        catch (Exception exception)
        {
            errorType = exception.GetType().Name;
            error = exception.Message;
            errorHResult = exception.HResult;
        }
        finally
        {
            if (streamStarted)
            {
                try { client?.Stop(); }
                catch (Exception exception) when (error is not null) { _ = exception; }
                finally { streamStoppedAt = DateTimeOffset.UtcNow; }
            }
            captureClient?.Dispose();
            readyEvent?.Dispose();
            client?.Dispose();
            if (mmcssHandle != IntPtr.Zero) AvRevertMmThreadCharacteristics(mmcssHandle);
        }

        stopwatch.Stop();
        var capturedFrames = bytesWritten / Math.Max(1, format.BlockAlign);
        var sequenceResult = sequenceOracle
            ? ContinuityOracle.AnalyzePcm16Stereo(captureStorage.AsSpan(0, checked((int)bytesWritten)))
            : (ContinuityOracleResult?)null;
        var qualification = CaptureQualification.Evaluate(new CaptureQualificationInput(
            seconds, format.SampleRate, bufferFrames, capturedFrames, bytesWritten,
            devicePositionDiscontinuityCount, discontinuityPacketCount, timestampErrorPacketCount,
            bufferErrorCount, silentPacketCount, callbackDeadlineMissCount, eventTimeoutCount,
            sequenceOracle, sequenceResult?.Outcome, error));
        var strictOutcome = qualification.StrictOutcome;
        var recordingDisposition = qualification.RecordingDisposition;

        var rawPath = Path.ChangeExtension(fullOutputPath, ".raw");
        var rawSha256 = Convert.ToHexString(SHA256.HashData(captureStorage.AsSpan(0, checked((int)bytesWritten)))).ToLowerInvariant();
        using (var rawFile = new FileStream(rawPath, FileMode.Create, FileAccess.Write, FileShare.Read))
            rawFile.Write(captureStorage, 0, checked((int)bytesWritten));
        using (var writer = new WaveFileWriter(fullOutputPath, format))
            writer.Write(captureStorage, 0, checked((int)bytesWritten));

        var receipt = new
        {
            schema = "usb-audio-capture-direct-v3",
            tool = "UsbAudioCapture",
            toolVersion = "1.4.0-strict-verdict-gates",
            outcome = strictContinuity ? strictOutcome : "NOT-RUN",
            strictOutcome,
            strictOutcomeReasons = qualification.StrictOutcomeReasons,
            recordingDisposition,
            recordingMeaning = "PASS means WAVE and raw evidence were written with captured bytes and no recorder exception; it does not mean the requested frame count or strict continuity gate passed.",
            sharedProcessingMode = shareMode == AudioClientShareMode.Shared
                ? !applySharedClientProperties ? "DEFAULT"
                    : rawSharedMode ? clientPropertiesSet ? "RAW_PROPERTIES_SET" : "RAW_REQUESTED_NOT_SET"
                    : clientPropertiesSet ? "OTHER_CATEGORY_SET" : "OTHER_CATEGORY_REQUESTED_NOT_SET"
                : "NOT-APPLICABLE",
            rawModeRequested = shareMode == AudioClientShareMode.Shared && rawSharedMode,
            clientPropertiesSet,
            rawStreamStarted = shareMode == AudioClientShareMode.Shared && rawSharedMode && clientPropertiesSet && streamStarted,
            initializationStage,
            strictContinuity,
            qualificationPolicy = "Strict PASS requires the requested frame count within the declared boundary tolerance, zero WASAPI position/flag/buffer/silent-packet errors, zero host service deadline misses, zero event wait timeouts, no recorder error, and a passing sequence oracle.",
            continuityScope = sequenceOracle
                ? "WASAPI device-position metadata plus the firmware's opt-in PCM16 frame-index/CRC sequence oracle."
                : "WASAPI capture device-position metadata only. Strict PASS requires the frame-index/CRC sequence oracle to be enabled.",
            sequenceOracle = sequenceResult?.ToObject(),
            apiPath = applySharedClientProperties
                ? "MMDevice.Activate(IAudioClient2), wrapped by NAudio AudioClient on one dedicated MTA thread"
                : "NAudio AudioClient / IAudioClient on one dedicated MTA thread",
            endpointName,
            mode = shareMode.ToString(),
            requestedFormat = format.ToString(),
            requestedSeconds = seconds,
            eventSync = true,
            bufferMilliseconds = shareMode == AudioClientShareMode.Exclusive ? bufferMilliseconds : (int?)null,
            hostEventWaitTimeoutMs = Math.Clamp(bufferMilliseconds * 3, 3, 500),
            defaultDevicePeriodTicks = defaultPeriodTicks,
            minimumDevicePeriodTicks = minimumPeriodTicks,
            requestedPeriodTicks,
            initializedPeriodTicks,
            bufferFrames,
            comApartment = "MTA",
            mmcssRequested = "Pro Audio",
            mmcssRegistered,
            hostElapsedSeconds = stopwatch.Elapsed.TotalSeconds,
            startedUtc = startedAt,
            streamStartedUtc = streamStartedAt,
            streamStoppedUtc = streamStoppedAt,
            waveFormat = new
            {
                format = format.ToString(),
                encoding = format.Encoding.ToString(),
                sampleRate = format.SampleRate,
                channels = format.Channels,
                bitsPerSample = format.BitsPerSample,
                blockAlign = format.BlockAlign,
            },
            packetCount,
            bytesWritten,
            capturedFrames,
            requestedFrames = qualification.RequestedFrames,
            frameCountToleranceFrames = qualification.FrameCountToleranceFrames,
            minimumRequiredFrames = qualification.MinimumRequiredFrames,
            enoughFrames = qualification.EnoughFrames,
            wavDurationSeconds = capturedFrames / (double)format.SampleRate,
            silentPacketCount,
            discontinuityPacketCount,
            dataDiscontinuityEvents,
            timestampErrorPacketCount,
            devicePositionDiscontinuityCount,
            devicePositionGapFrames,
            devicePositionOverlapFrames,
            devicePositionGapDetails,
            firstDevicePosition,
            lastDevicePositionEnd,
            zeroFrameDrainEndCount,
            bufferErrorCount,
            eventTimeoutCount,
            hostServiceDeadlineMissCount = callbackDeadlineMissCount,
            hostPacketServiceTime = new
            {
                maxObservedUs = maxServiceMicroseconds,
                distribution = HistogramToObject(serviceTimeHistogram),
            },
            packetQpcInterarrival = new
            {
                maxObservedUs = maxPacketArrivalMicroseconds,
                distribution = HistogramToObject(packetArrivalHistogram),
            },
            firstQpcPosition,
            lastQpcPosition,
            errorType,
            errorHResult = errorHResult is null ? null : $"0x{errorHResult.Value:X8}",
            error,
            wavPath = Path.GetFileName(fullOutputPath),
            rawPath = Path.GetFileName(rawPath),
            rawSha256,
        };
        var receiptPath = Path.ChangeExtension(fullOutputPath, ".receipt.json");
        File.WriteAllText(receiptPath, JsonSerializer.Serialize(receipt, new JsonSerializerOptions { WriteIndented = true }));
        Console.WriteLine(JsonSerializer.Serialize(receipt, new JsonSerializerOptions { WriteIndented = true }));

        if (!strictContinuity)
            return recordingDisposition == "PASS" ? 0 : 4;
        return strictOutcome switch { "PASS" => 0, "FAIL" => 3, _ => 4 };
    }

    private static AudioClient ActivateAudioClient2(MMDevice endpoint, out IAudioClient2 client2)
    {
        var deviceInterfaceField = typeof(MMDevice).GetField(
            "deviceInterface", System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.NonPublic)
            ?? throw new MissingFieldException(typeof(MMDevice).FullName, "deviceInterface");
        if (deviceInterfaceField.GetValue(endpoint) is not INativeMmDevice deviceInterface)
            throw new InvalidOperationException("WASAPI MMDevice interface is unavailable.");

        var interfaceId = typeof(IAudioClient2).GUID;
        Marshal.ThrowExceptionForHR(deviceInterface.Activate(ref interfaceId, 0x17, IntPtr.Zero, out var activatedClient));
        if (activatedClient is not IAudioClient2 activatedClient2)
        {
            throw new InvalidOperationException("MMDevice.Activate did not return IAudioClient2.");
        }
        client2 = activatedClient2;
        return new AudioClient((IAudioClient)activatedClient2);
    }

    private static void SetAudioClientProperties(IAudioClient2 audioClient2, AudioClientStreamOptions options)
    {
        // NAudio 2.2.1's imported IAudioClient2 method returns AUDCLNT_E_NOT_INITIALIZED
        // on this endpoint even though direct activation succeeds. Invoke the same COM slot
        // directly so we preserve the actual HRESULT and can use shared RAW capture.
        const int expectedAudioClientPropertiesSize = 16;
        var propertiesSize = Marshal.SizeOf<AudioClientProperties>();
        if (propertiesSize != expectedAudioClientPropertiesSize)
            throw new InvalidOperationException($"Unexpected AudioClientProperties ABI size: {propertiesSize} bytes.");

        var properties = new AudioClientProperties
        {
            cbSize = (uint)propertiesSize,
            bIsOffload = 0,
            eCategory = AudioStreamCategory.Other,
            Options = options,
        };
        var propertiesPointer = Marshal.AllocHGlobal(propertiesSize);
        try
        {
            Marshal.StructureToPtr(properties, propertiesPointer, false);
            var unknown = Marshal.GetIUnknownForObject(audioClient2);
            IntPtr audioClient2Pointer = IntPtr.Zero;
            try
            {
                var interfaceId = typeof(IAudioClient2).GUID;
                Marshal.ThrowExceptionForHR(Marshal.QueryInterface(unknown, ref interfaceId, out audioClient2Pointer));
                var vtable = Marshal.ReadIntPtr(audioClient2Pointer);
                var setPropertiesPointer = Marshal.ReadIntPtr(vtable, IAudioClient2SetClientPropertiesVtableSlot * IntPtr.Size);
                var setProperties = Marshal.GetDelegateForFunctionPointer<SetClientPropertiesNative>(setPropertiesPointer);
                var result = setProperties(audioClient2Pointer, propertiesPointer);
                if (result < 0)
                    Marshal.ThrowExceptionForHR(result);
            }
            finally
            {
                if (audioClient2Pointer != IntPtr.Zero) Marshal.Release(audioClient2Pointer);
                Marshal.Release(unknown);
            }
        }
        finally
        {
            Marshal.FreeHGlobal(propertiesPointer);
        }
    }

    private static void RecordHistogram(long[] histogram, long valueMicroseconds)
    {
        var bucket = 0;
        while (bucket < HistogramUpperBoundsMicroseconds.Length && valueMicroseconds > HistogramUpperBoundsMicroseconds[bucket])
            bucket++;
        histogram[bucket]++;
    }

    private static long PercentileUpperBound(long[] histogram, long count, double percentile)
    {
        if (count == 0) return 0;
        var target = (long)Math.Ceiling(count * percentile);
        long seen = 0;
        for (var i = 0; i < histogram.Length; i++)
        {
            seen += histogram[i];
            if (seen >= target)
                return i < HistogramUpperBoundsMicroseconds.Length ? HistogramUpperBoundsMicroseconds[i] : -1;
        }
        return -1;
    }

    private static object HistogramToObject(long[] histogram)
    {
        var count = histogram.Sum();
        return new
        {
            samples = count,
            p50UpperBoundUs = PercentileUpperBound(histogram, count, 0.50),
            p95UpperBoundUs = PercentileUpperBound(histogram, count, 0.95),
            p99UpperBoundUs = PercentileUpperBound(histogram, count, 0.99),
            over10msSamples = histogram[^1],
        };
    }

    [DllImport("avrt.dll", CharSet = CharSet.Unicode, EntryPoint = "AvSetMmThreadCharacteristicsW")]
    private static extern IntPtr AvSetMmThreadCharacteristicsW(string taskName, ref uint taskIndex);

    [DllImport("avrt.dll", EntryPoint = "AvRevertMmThreadCharacteristics")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool AvRevertMmThreadCharacteristics(IntPtr mmcssHandle);
}

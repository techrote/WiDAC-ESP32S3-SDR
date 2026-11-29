using System.Buffers.Binary;
using System.Collections.Generic;

internal readonly record struct ContinuityOracleResult(
    string Outcome,
    long CompleteFrames,
    long ValidSequenceFrames,
    long CorruptedFrames,
    long MissingFrames,
    long DuplicateFrames,
    long ReorderedFrames,
    long UnexpectedSequenceResets,
    int TrailingBytes,
    uint? FirstSequence,
    uint? LastSequence)
{
    public object ToObject() => new
    {
        outcome = Outcome,
        completeFrames = CompleteFrames,
        validSequenceFrames = ValidSequenceFrames,
        corruptedFrames = CorruptedFrames,
        missingFrames = MissingFrames,
        duplicateFrames = DuplicateFrames,
        reorderedFrames = ReorderedFrames,
        unexpectedSequenceResets = UnexpectedSequenceResets,
        trailingBytes = TrailingBytes,
        firstSequence = FirstSequence,
        lastSequence = LastSequence,
        description = "Stereo PCM16 frame counter: each left/right sample pair stores one 24-bit modulo sequence and CRC-8. The analyzer buffers a 64-frame reorder window and detects a reset to zero away from the natural modulo boundary. This full-range diagnostic must not be monitored audibly.",
    };
}

internal static class ContinuityOracle
{
    private const uint SequenceMask = 0x00ff_ffff;
    private const uint SequenceHalfRange = 0x0080_0000;
    private const int ReorderWindowFrames = 64;

    public static byte[] GeneratePcm16Stereo(int frames, uint firstSequence = 0)
    {
        if (frames < 0) throw new ArgumentOutOfRangeException(nameof(frames));
        var pcm = new byte[checked(frames * 4)];
        var sequence = firstSequence & SequenceMask;
        for (var frame = 0; frame < frames; frame++)
        {
            WriteFrame(pcm.AsSpan(frame * 4, 4), sequence);
            sequence = (sequence + 1) & SequenceMask;
        }
        return pcm;
    }

    public static ContinuityOracleResult AnalyzePcm16Stereo(ReadOnlySpan<byte> pcm)
    {
        var completeFrames = pcm.Length / 4;
        var trailingBytes = pcm.Length % 4;
        long validSequenceFrames = 0;
        long corruptedFrames = 0;
        long missingFrames = 0;
        long duplicateFrames = 0;
        long reorderedFrames = 0;
        long unexpectedSequenceResets = 0;
        uint? firstSequence = null;
        uint? lastObservedSequence = null;
        uint? expectedSequence = null;

        var recentSequenceOrder = new Queue<uint>(ReorderWindowFrames);
        var recentSequenceSet = new HashSet<uint>();
        var pendingSequences = new uint[ReorderWindowFrames];
        var pendingSequenceCount = 0;

        for (var frame = 0; frame < completeFrames; frame++)
        {
            if (!TryReadSequence(pcm, frame, out var sequence))
            {
                corruptedFrames++;
                continue;
            }

            validSequenceFrames++;
            firstSequence ??= sequence;
            lastObservedSequence = sequence;

            if (!expectedSequence.HasValue)
            {
                expectedSequence = (sequence + 1) & SequenceMask;
                RememberSequence(sequence, recentSequenceOrder, recentSequenceSet);
                continue;
            }

            var expected = expectedSequence.Value;
            var lastAccepted = (expected - 1) & SequenceMask;
            if (sequence == 0 && lastAccepted > ReorderWindowFrames &&
                lastAccepted < SequenceMask - ReorderWindowFrames && expected != 0)
            {
                unexpectedSequenceResets++;
                pendingSequenceCount = 0;
                recentSequenceOrder.Clear();
                recentSequenceSet.Clear();
                expectedSequence = 1;
                RememberSequence(0, recentSequenceOrder, recentSequenceSet);
                continue;
            }

            if (recentSequenceSet.Contains(sequence))
            {
                duplicateFrames++;
                continue;
            }
            RememberSequence(sequence, recentSequenceOrder, recentSequenceSet);

            var forwardDistance = (sequence - expected) & SequenceMask;
            if (forwardDistance == 0)
            {
                expectedSequence = (sequence + 1) & SequenceMask;
                while (TryRemovePending(expectedSequence.Value, pendingSequences, ref pendingSequenceCount))
                {
                    reorderedFrames++;
                    expectedSequence = (expectedSequence.Value + 1) & SequenceMask;
                }
            }
            else if (forwardDistance < SequenceHalfRange)
            {
                if (forwardDistance > ReorderWindowFrames)
                {
                    missingFrames += forwardDistance - pendingSequenceCount;
                    reorderedFrames += CountPendingInversions(pendingSequences, pendingSequenceCount, expected);
                    pendingSequenceCount = 0;
                    expectedSequence = (sequence + 1) & SequenceMask;
                }
                else
                {
                    pendingSequences[pendingSequenceCount++] = sequence;
                }
            }
            else
            {
                reorderedFrames++;
            }
        }

        if (expectedSequence.HasValue && pendingSequenceCount > 0)
        {
            var maxForwardDistance = 0u;
            for (var index = 0; index < pendingSequenceCount; index++)
            {
                var distance = (pendingSequences[index] - expectedSequence.Value) & SequenceMask;
                if (distance > maxForwardDistance) maxForwardDistance = distance;
            }
            missingFrames += (long)maxForwardDistance + 1 - pendingSequenceCount;
            reorderedFrames += CountPendingInversions(pendingSequences, pendingSequenceCount, expectedSequence.Value);
        }

        var outcome = completeFrames == 0 || validSequenceFrames == 0 && corruptedFrames == 0
            ? "INCONCLUSIVE"
            : trailingBytes != 0 || corruptedFrames != 0 || missingFrames != 0 || duplicateFrames != 0 ||
              reorderedFrames != 0 || unexpectedSequenceResets != 0
                ? "FAIL"
                : "PASS";
        return new ContinuityOracleResult(outcome, completeFrames, validSequenceFrames, corruptedFrames,
            missingFrames, duplicateFrames, reorderedFrames, unexpectedSequenceResets, trailingBytes,
            firstSequence, lastObservedSequence);
    }

    public static object SelfCheck()
    {
        const uint wrapStart = 0x00ff_fc00;
        var reference = GeneratePcm16Stereo(2048, wrapStart);
        var exact = AnalyzePcm16Stereo(reference);
        var expectedLast = (wrapStart + 2047) & SequenceMask;
        if (exact.Outcome != "PASS" || exact.ValidSequenceFrames != 2048 ||
            exact.FirstSequence != wrapStart || exact.LastSequence != expectedLast || expectedLast >= wrapStart)
            throw new InvalidOperationException("The deterministic continuity reference did not validate across the modulo wrap.");

        var missing = AnalyzePcm16Stereo(DeleteFrames(reference, 701, 1));
        var missing480 = AnalyzePcm16Stereo(DeleteFrames(reference, 701, 480));
        var missing2880 = AnalyzePcm16Stereo(DeleteFrames(GeneratePcm16Stereo(8192), 701, 2880));
        if (missing.Outcome != "FAIL" || missing.MissingFrames != 1 ||
            missing480.Outcome != "FAIL" || missing480.MissingFrames != 480 ||
            missing2880.Outcome != "FAIL" || missing2880.MissingFrames != 2880)
            throw new InvalidOperationException("The continuity oracle did not identify injected one, 480, and 2880 frame losses.");

        var duplicated = AnalyzePcm16Stereo(InsertFrame(reference, 701, 701));
        if (duplicated.Outcome != "FAIL" || duplicated.DuplicateFrames != 1)
            throw new InvalidOperationException("The continuity oracle did not identify one duplicated frame.");

        var reordered = AnalyzePcm16Stereo(SwapAdjacentFrames(reference, 701));
        if (reordered.Outcome != "FAIL" || reordered.ReorderedFrames == 0 || reordered.MissingFrames != 0)
            throw new InvalidOperationException("The continuity oracle did not classify reordered frames independently of loss.");

        var corrupted = (byte[])reference.Clone();
        corrupted[701 * 4] ^= 0x01;
        var corruptedResult = AnalyzePcm16Stereo(corrupted);
        if (corruptedResult.Outcome != "FAIL" || corruptedResult.CorruptedFrames == 0)
            throw new InvalidOperationException("The continuity oracle did not identify a corrupted frame.");

        var channelSwapped = AnalyzePcm16Stereo(SwapChannels(reference));
        if (channelSwapped.Outcome != "FAIL" || channelSwapped.CorruptedFrames == 0)
            throw new InvalidOperationException("The continuity oracle did not reject a stereo channel swap.");

        var truncated = AnalyzePcm16Stereo(reference.AsSpan(0, reference.Length - 1));
        if (truncated.Outcome != "FAIL" || truncated.TrailingBytes != 3)
            throw new InvalidOperationException("The continuity oracle did not reject a truncated stereo frame.");

        var resetSource = GeneratePcm16Stereo(512);
        var resetThenRestart = new byte[resetSource.Length * 2];
        resetSource.CopyTo(resetThenRestart, 0);
        resetSource.CopyTo(resetThenRestart, resetSource.Length);
        var resetResult = AnalyzePcm16Stereo(resetThenRestart);
        if (resetResult.Outcome != "FAIL" || resetResult.UnexpectedSequenceResets != 1)
            throw new InvalidOperationException("The continuity oracle did not identify a reset to zero.");

        return new
        {
            exactWrappedReference = exact.ToObject(),
            negativeChecks = new
            {
                missingFrameRejected = missing.MissingFrames == 1,
                missing480FrameRunRejected = missing480.MissingFrames == 480,
                missing2880FrameRunRejected = missing2880.MissingFrames == 2880,
                duplicateFrameRejected = duplicated.DuplicateFrames == 1,
                reorderedFramesSeparatedFromLoss = reordered.ReorderedFrames > 0 && reordered.MissingFrames == 0,
                corruptedFrameRejected = corruptedResult.CorruptedFrames > 0,
                channelSwapRejected = channelSwapped.CorruptedFrames > 0,
                truncatedFrameRejected = truncated.TrailingBytes == 3,
                sequenceResetRejected = resetResult.UnexpectedSequenceResets == 1,
            },
        };
    }

    private static bool TryReadSequence(ReadOnlySpan<byte> pcm, int frame, out uint sequence)
    {
        var offset = frame * 4;
        var left = (ushort)BinaryPrimitives.ReadInt16LittleEndian(pcm.Slice(offset, 2));
        var right = (ushort)BinaryPrimitives.ReadInt16LittleEndian(pcm.Slice(offset + 2, 2));
        var word = (uint)left | ((uint)right << 16);
        sequence = word & SequenceMask;
        return (byte)(word >> 24) == Checksum(sequence);
    }

    private static void RememberSequence(uint sequence, Queue<uint> recentSequenceOrder, HashSet<uint> recentSequenceSet)
    {
        recentSequenceOrder.Enqueue(sequence);
        recentSequenceSet.Add(sequence);
        if (recentSequenceOrder.Count > ReorderWindowFrames)
            recentSequenceSet.Remove(recentSequenceOrder.Dequeue());
    }

    private static bool TryRemovePending(uint sequence, uint[] pendingSequences, ref int count)
    {
        for (var index = 0; index < count; index++)
        {
            if (pendingSequences[index] != sequence) continue;
            pendingSequences[index] = pendingSequences[count - 1];
            count--;
            return true;
        }
        return false;
    }

    private static long CountPendingInversions(uint[] pendingSequences, int count, uint expected)
    {
        long inversions = 0;
        uint maxSeenDistance = 0;
        for (var index = 0; index < count; index++)
        {
            var distance = (pendingSequences[index] - expected) & SequenceMask;
            if (index > 0 && distance < maxSeenDistance) inversions++;
            else if (distance > maxSeenDistance) maxSeenDistance = distance;
        }
        return inversions;
    }

    private static void WriteFrame(Span<byte> destination, uint sequence)
    {
        var word = sequence | ((uint)Checksum(sequence) << 24);
        BinaryPrimitives.WriteInt16LittleEndian(destination, (short)(ushort)word);
        BinaryPrimitives.WriteInt16LittleEndian(destination[2..], (short)(ushort)(word >> 16));
    }

    private static byte Checksum(uint sequence)
    {
        byte crc = 0xa7;
        for (var byteIndex = 0; byteIndex < 3; byteIndex++)
        {
            crc ^= (byte)(sequence >> (byteIndex * 8));
            for (var bit = 0; bit < 8; bit++)
                crc = (byte)((crc & 0x80) != 0 ? (crc << 1) ^ 0x07 : crc << 1);
        }
        return crc;
    }

    private static byte[] DeleteFrames(byte[] input, int firstFrame, int frameCount)
    {
        var byteCount = checked(frameCount * 4);
        var byteOffset = checked(firstFrame * 4);
        if (firstFrame < 0 || frameCount < 0 || byteOffset + byteCount > input.Length)
            throw new ArgumentOutOfRangeException(nameof(frameCount));
        var output = new byte[input.Length - byteCount];
        input.AsSpan(0, byteOffset).CopyTo(output);
        input.AsSpan(byteOffset + byteCount).CopyTo(output.AsSpan(byteOffset));
        return output;
    }

    private static byte[] InsertFrame(byte[] input, int sourceFrame, int destinationFrame)
    {
        var output = new byte[input.Length + 4];
        input.AsSpan(0, destinationFrame * 4).CopyTo(output);
        input.AsSpan(sourceFrame * 4, 4).CopyTo(output.AsSpan(destinationFrame * 4));
        input.AsSpan(destinationFrame * 4).CopyTo(output.AsSpan((destinationFrame + 1) * 4));
        return output;
    }

    private static byte[] SwapAdjacentFrames(byte[] input, int frame)
    {
        var output = (byte[])input.Clone();
        input.AsSpan(frame * 4, 4).CopyTo(output.AsSpan((frame + 1) * 4));
        input.AsSpan((frame + 1) * 4, 4).CopyTo(output.AsSpan(frame * 4));
        return output;
    }

    private static byte[] SwapChannels(byte[] input)
    {
        var output = (byte[])input.Clone();
        for (var frame = 0; frame < output.Length / 4; frame++)
        {
            var offset = frame * 4;
            output[offset] = input[offset + 2];
            output[offset + 1] = input[offset + 3];
            output[offset + 2] = input[offset];
            output[offset + 3] = input[offset + 1];
        }
        return output;
    }
}

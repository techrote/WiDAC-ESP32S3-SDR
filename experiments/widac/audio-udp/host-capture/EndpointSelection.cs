internal readonly record struct AudioEndpointDescriptor(
    string Id,
    string Name,
    bool IsActive,
    bool IsCapture);

internal static class EndpointSelection
{
    public static bool IsEligible(AudioEndpointDescriptor endpoint, string? expectedName, string? expectedId)
    {
        if (!endpoint.IsActive || !endpoint.IsCapture)
            return false;
        if (expectedId is not null && !string.Equals(endpoint.Id, expectedId, StringComparison.OrdinalIgnoreCase))
            return false;
        if (expectedName is not null && !string.Equals(endpoint.Name, expectedName, StringComparison.OrdinalIgnoreCase))
            return false;
        return expectedId is not null || expectedName is not null;
    }

    public static bool HasUniqueMatch(IEnumerable<AudioEndpointDescriptor> endpoints,
        string? expectedName, string? expectedId) =>
        endpoints.Count(endpoint => IsEligible(endpoint, expectedName, expectedId)) == 1;

    public static object SelfCheck()
    {
        var candidates = new[]
        {
            new AudioEndpointDescriptor("capture-A", "Microphone", true, true),
            new AudioEndpointDescriptor("capture-B", "Microphone", true, true),
            new AudioEndpointDescriptor("render-A", "Speakers", true, false),
            new AudioEndpointDescriptor("inactive-A", "Old Microphone", false, true),
        };
        var exactIdAccepted = HasUniqueMatch(candidates, "Microphone", "capture-A");
        var missingIdRejected = !HasUniqueMatch(candidates, "Microphone", "missing");
        var wrongNameRejected = !HasUniqueMatch(candidates, "Speakers", "capture-A");
        var renderEndpointRejected = !HasUniqueMatch(candidates, "Speakers", "render-A");
        var inactiveEndpointRejected = !HasUniqueMatch(candidates, "Old Microphone", "inactive-A");
        var duplicateFriendlyNameRejected = !HasUniqueMatch(candidates, "Microphone", null);

        if (!exactIdAccepted || !missingIdRejected || !wrongNameRejected || !renderEndpointRejected ||
            !inactiveEndpointRejected || !duplicateFriendlyNameRejected)
            throw new InvalidOperationException("Capture endpoint selection admitted an invalid or ambiguous device.");

        return new
        {
            exactIdWithMatchingNameAccepted = exactIdAccepted,
            missingDeviceIdRejected = missingIdRejected,
            mismatchedIdAndNameRejected = wrongNameRejected,
            playbackEndpointRejected = renderEndpointRejected,
            inactiveEndpointRejected = inactiveEndpointRejected,
            duplicateFriendlyNameRejected = duplicateFriendlyNameRejected,
        };
    }
}

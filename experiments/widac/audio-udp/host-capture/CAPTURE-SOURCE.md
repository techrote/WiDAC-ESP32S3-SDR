# Capture utility provenance

The capture and continuity-oracle source in this directory was copied from
`techrote/USBaudio-ESP32S3` PR #28 at commit
`12741dfa614b7adc75fc99dfcdf9fa002698ad8e` from
`tools/usb_audio_capture/`. The seven files below are byte-identical to that
checkout. This is a provenance record; the utility remains independently
buildable here and does not require the USB audio repository at runtime.

| File | SHA-256 |
|---|---|
| `CaptureQualification.cs` | `89e43cc9a5a313193c16496deaedb7300c9fff544c91ec18a268420a091ee484` |
| `ContinuityOracle.cs` | `57d65a1f9b7e788ffac09ca822da1dea51d27ef07e71105b4fc5db229a150017` |
| `DirectWasapiCapture.cs` | `86483a58f6b31c7a00173f251ac4f114aee41115cb06ca78278ba2bf6761daee` |
| `EndpointSelection.cs` | `d4e2c14873cf70656aa7b1cf1ef3e1bd14745c9316d2b280a25732a6d4b876d0` |
| `Program.cs` | `acb54d4dc5c27cf64c2ea5cfa426a9c94c2312548e508cca359d11e4b6c75ee2` |
| `UsbAudioCapture.csproj` | `985391b6d3709f77f9d0f6dcabf076021d1c732f26f38de4990f8816c179aea6` |
| `packages.lock.json` | `daf32332888ce71e01e64ec469ced19076174fd4621a0feddb4b2717523c050d` |

Build and offline self-check on Windows:

```powershell
dotnet restore --locked-mode
dotnet build --no-restore -c Release
dotnet .\bin\Release\net8.0-windows\UsbAudioCapture.dll --self-check
```

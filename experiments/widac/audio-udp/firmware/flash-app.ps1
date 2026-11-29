param(
    [Parameter(Mandatory = $true)][ValidatePattern('^COM[0-9]+$')][string]$Port,
    [Parameter(Mandatory = $true)][ValidateSet('tx', 'rx')][string]$Role,
    [Parameter(Mandatory = $true)][string]$BuildRoot,
    [string]$PythonPath = 'C:\Espressif\python_env\idf5.5_py3.12_env\Scripts\python.exe'
)

$ErrorActionPreference = 'Stop'
$build = [IO.Path]::GetFullPath($BuildRoot)
$python = [IO.Path]::GetFullPath($PythonPath)
$receiptPath = Join-Path $build "widac-$Role-build-receipt.json"

if (-not (Test-Path -LiteralPath $python -PathType Leaf)) {
    throw "Python executable not found: $python"
}
if (-not (Test-Path -LiteralPath $receiptPath -PathType Leaf)) {
    throw "Role build receipt not found: $receiptPath"
}

$receipt = Get-Content -LiteralPath $receiptPath -Raw | ConvertFrom-Json
if ($receipt.schema -ne 'widac-audio-udp-build-receipt-v1' -or
    $receipt.role -ne $Role -or
    $receipt.target -ne 'esp32s3' -or
    $receipt.source_dirty -ne $false) {
    throw 'Build receipt role, target, schema, or clean-source status does not match.'
}

$image = Join-Path $build $receipt.image
if (-not (Test-Path -LiteralPath $image -PathType Leaf)) {
    throw "App image not found: $image"
}
$actual = Get-FileHash -LiteralPath $image -Algorithm SHA256
$length = (Get-Item -LiteralPath $image).Length
if ($actual.Hash.ToLowerInvariant() -ne $receipt.image_sha256.ToLowerInvariant() -or
    $length -ne [long]$receipt.image_size_bytes) {
    throw 'App image does not match the role build receipt.'
}

Write-Host "WiDAC $Role app: $length bytes, SHA-256 $($actual.Hash)"
Write-Host "Checking ESP32-S3 ROM and flash ID on $Port (read-only)."
$flashOutput = & $python -m esptool --chip esp32s3 --port $Port --baud 460800 --before no_reset --after no_reset flash_id 2>&1
$flashExitCode = $LASTEXITCODE
if ($flashExitCode -ne 0) {
    $flashOutput | ForEach-Object { Write-Host $_ }
    throw 'Read-only ESP32-S3 flash identification failed.'
}
$flashText = $flashOutput -join "`n"
$flashMatch = [regex]::Match($flashText, 'Detected flash size:\s*(\d+)\s*(MB|KB)', [System.Text.RegularExpressions.RegexOptions]::IgnoreCase)
if (-not $flashMatch.Success) {
    $flashOutput | ForEach-Object { Write-Host $_ }
    throw 'esptool did not report a detected flash capacity.'
}
$flashBytes = [long]$flashMatch.Groups[1].Value
if ($flashMatch.Groups[2].Value -ieq 'MB') { $flashBytes *= 1MB } else { $flashBytes *= 1KB }
if ($flashBytes -lt (0x10000 + $length)) {
    throw "Detected flash capacity $flashBytes bytes is too small for this app image at 0x10000."
}
Write-Host "Detected ESP32-S3 flash capacity: $flashBytes bytes."

Write-Host "Writing only the app image at 0x10000 on $Port, then verifying it."
& $python -m esptool --chip esp32s3 --port $Port --baud 460800 --before no_reset --after hard_reset write_flash --flash_mode dio --verify 0x10000 $image
if ($LASTEXITCODE -ne 0) { throw 'Application write or read-back verification failed.' }
Write-Host "WiDAC $Role app installed and verified on $Port."

param(
    [Parameter(Mandatory=$true)][string]$IdfRoot,
    [Parameter(Mandatory=$true)][string]$IdfToolsRoot,
    [Parameter(Mandatory=$true)][string]$OutputRoot,
    [ValidateSet('tx','rx')][string]$Role='tx',
    [ValidateSet('1','6','11','13')][string]$ApChannel='6',
    [ValidateSet('01','AT','AU','BE','BG','BR','CA','CH','CN','CY','CZ','DE','DK','EE','ES','FI','FR','GB','GR','HK','HR','HU','IE','IN','IS','IT','JP','KR','LI','LT','LU','LV','MT','MX','NL','NO','NZ','PL','PT','RO','SE','SI','SK','TW','US')][string]$WifiCountryCode='01',
    [ValidatePattern('^[A-Z0-9-]{1,26}$')][string]$NetworkTag='LINK-24',
    [string]$ExtraSdkconfigDefaults='',
    [ValidateSet('original','clock-v2','compact-rx','linear-v3','linear-v2-control','estimator','estimator-q16','estimator-tracking','estimator-phase','phase-v2-control','observer-servo','resampler','resampler-fir8','resampler-fir16','jitter','lifecycle','usb-demand','usb-demand-centered','usb-demand-hybrid','diagnostic-centered','packet-recovery','packet-recovery-hold','packet-recovery-guarded','balanced-centered','resilient-centered','resilient-1200-centered','fidelity-centered','balanced-v2','resilient-v2','fidelity-v2','integrated-low','integrated-balanced','integrated-resilient')][string]$RxProfile='original',
    [switch]$RxClockV2,
    [switch]$RxClockLog,
    [switch]$RxCompactRam,
    [switch]$RxRuntimeMetrics,
    [switch]$SpeakerHandoff,
    [switch]$DuplexExperiment,
    [switch]$RxV2Control,
    [switch]$RxUsbHybrid
)
$ErrorActionPreference='Stop'
$sdkCommit=(& git -C $IdfRoot rev-parse HEAD).Trim()
if($sdkCommit -ne '880a203ae603d08a94d06aa01e0d6761958e5e9e') {
    throw "Pinned ESP-IDF 5.5.6 commit required; found $sdkCommit"
}
if($Role -eq 'tx' -and $ApChannel -eq '13' -and $WifiCountryCode -eq '01') {
    throw 'Channel 13 requires an explicit local regulatory country. For the UK test profile pass -WifiCountryCode GB.'
}
$build=[IO.Path]::GetFullPath($OutputRoot)
$sdkconfig=Join-Path $build 'sdkconfig'
$env:IDF_TOOLS_PATH=[IO.Path]::GetFullPath($IdfToolsRoot)
. (Join-Path $IdfRoot 'export.ps1')
$idfPy=Join-Path $IdfRoot 'tools/idf.py'
$configureArgs=@(
    '-C',$PSScriptRoot,'-B',$build,
    '-D','IDF_TARGET=esp32s3',
    '-D','CMAKE_EXPORT_COMPILE_COMMANDS=ON',
    '-D',"SDKCONFIG=$sdkconfig",
    '-D',"WIDAC_ROLE=$Role",
    '-D',"WIDAC_WIFI_COUNTRY_CODE=$WifiCountryCode",
    '-D',"WIDAC_NETWORK_TAG=$NetworkTag"
)
$configureArgs += @('-D',"WIDAC_RX_PROFILE=$RxProfile")
$configureArgs += @('-D',('WIDAC_RX_CLOCK_V2=' + $(if($RxClockV2){'ON'}else{'OFF'})))
$configureArgs += @('-D',('WIDAC_RX_CLOCK_LOG=' + $(if($RxClockLog){'ON'}else{'OFF'})))
$configureArgs += @('-D',('WIDAC_RX_COMPACT_RAM=' + $(if($RxCompactRam){'ON'}else{'OFF'})))
$configureArgs += @('-D',('WIDAC_RX_RUNTIME_METRICS=' + $(if($RxRuntimeMetrics){'ON'}else{'OFF'})))
$configureArgs += @('-D',('WIDAC_SPK_HANDOFF=' + $(if($SpeakerHandoff){'ON'}else{'OFF'})))
$configureArgs += @('-D',('WIDAC_DUPLEX_EXPERIMENT=' + $(if($DuplexExperiment){'ON'}else{'OFF'})))
$configureArgs += @('-D',('WIDAC_RX_V2_CONTROL=' + $(if($RxV2Control){'ON'}else{'OFF'})))
$configureArgs += @('-D',('WIDAC_RX_USB_HYBRID=' + $(if($RxUsbHybrid){'ON'}else{'OFF'})))
if($Role -eq 'tx') { $configureArgs += @('-D',"WIDAC_AP_CHANNEL=$ApChannel") }
if($ExtraSdkconfigDefaults) {
    $extraDefaults=(Resolve-Path -LiteralPath $ExtraSdkconfigDefaults).Path
    $baseDefaults=(Join-Path $PSScriptRoot 'sdkconfig.defaults')
    $configureArgs += @('-D',"SDKCONFIG_DEFAULTS=$baseDefaults;$extraDefaults")
}
python $idfPy @configureArgs reconfigure
if($LASTEXITCODE -ne 0) { throw "WiDAC $Role firmware build failed." }
python (Join-Path $PSScriptRoot 'patch_tinyusb_hid_instrumentation.py') `
    --component-root (Join-Path $PSScriptRoot 'managed_components/espressif__tinyusb') `
    --lock-path (Join-Path $PSScriptRoot 'dependencies.lock')
if($LASTEXITCODE -ne 0) { throw 'Pinned TinyUSB HID-IN instrumentation patch failed.' }
python $idfPy @configureArgs build
if($LASTEXITCODE -ne 0) { throw "WiDAC $Role firmware build failed." }
python (Join-Path $PSScriptRoot 'receipt.py') `
    --build $build --sdk $IdfRoot --role $Role --ap-channel $ApChannel `
    --wifi-country-code $WifiCountryCode --network-tag $NetworkTag
if($LASTEXITCODE -ne 0) { throw 'WiDAC build receipt generation failed.' }

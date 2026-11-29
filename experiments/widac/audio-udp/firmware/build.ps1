param(
    [Parameter(Mandatory=$true)][string]$IdfRoot,
    [Parameter(Mandatory=$true)][string]$IdfToolsRoot,
    [Parameter(Mandatory=$true)][string]$OutputRoot,
    [ValidateSet('tx','rx')][string]$Role='tx'
)
$ErrorActionPreference='Stop'
$sdkCommit=(& git -C $IdfRoot rev-parse HEAD).Trim()
if($sdkCommit -ne '880a203ae603d08a94d06aa01e0d6761958e5e9e') {
    throw "Pinned ESP-IDF 5.5.6 commit required; found $sdkCommit"
}
$build=[IO.Path]::GetFullPath($OutputRoot)
$env:IDF_TOOLS_PATH=[IO.Path]::GetFullPath($IdfToolsRoot)
. (Join-Path $IdfRoot 'export.ps1')
$idfPy=Join-Path $IdfRoot 'tools/idf.py'
python $idfPy -C $PSScriptRoot -B $build -D IDF_TARGET=esp32s3 -D WIDAC_ROLE=$Role reconfigure build
if($LASTEXITCODE -ne 0) { throw "WiDAC $Role firmware build failed." }
python (Join-Path $PSScriptRoot 'receipt.py') --build $build --sdk $IdfRoot --role $Role
if($LASTEXITCODE -ne 0) { throw 'WiDAC build receipt generation failed.' }

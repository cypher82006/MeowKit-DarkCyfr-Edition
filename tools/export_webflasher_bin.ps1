<#
.SYNOPSIS
    Merges PlatformIO ESP32-S3 build artifacts into a single flashable .bin
    for the DarkCyfr MeowKit-S3 WebFlasher and updates firmware/manifest.json.
#>
param(
    [string]$Version = "v1.3.0",
    [string]$ReleaseName = "MeowKit-S3 DarkCyfr Edition",
    [string]$Notes = "Upstream v1.0.4 sync (ST25R3916 NFC, Momentum IR, BLE BadUSB PIN pairing) + 8 MB Octal PSRAM Lua 5.4/Wasm3 runtime + Wi-Fi decloaker."
)

$ErrorActionPreference = "Stop"

$repoRoot = Split-Path $PSScriptRoot -Parent
$pioBuild = Join-Path $repoRoot ".pio\build\esp32s3box"
$outDir   = Join-Path $repoRoot "webflasher\firmware"
New-Item -ItemType Directory -Path $outDir -Force | Out-Null

$bootloader = Join-Path $pioBuild "bootloader.bin"
$partitions = Join-Path $pioBuild "partitions.bin"
$firmware   = Join-Path $pioBuild "firmware.bin"
$bootApp0   = Join-Path $env:USERPROFILE ".platformio\packages\framework-arduinoespressif32\tools\partitions\boot_app0.bin"
$esptoolPy  = Join-Path $env:USERPROFILE ".platformio\packages\tool-esptoolpy\esptool.py"
$pioPython  = Join-Path $env:USERPROFILE ".platformio\penv\Scripts\python.exe"
if (-not (Test-Path $pioPython)) { $pioPython = "python" }

foreach ($f in @($bootloader, $partitions, $firmware, $bootApp0, $esptoolPy)) {
    if (-not (Test-Path $f)) {
        throw "Required build artifact missing: $f (run PlatformIO build first)"
    }
}

$safeVer  = $Version -replace '[^a-zA-Z0-9._-]', ''
$binName  = "meowkit-darkcyfr-$safeVer-merged.bin"
$outBin   = Join-Path $outDir $binName

Write-Host "[*] Merging ESP32-S3 QIO 16MB image -> $outBin" -ForegroundColor Cyan
& $pioPython $esptoolPy --chip esp32s3 merge_bin `
    -o $outBin `
    --flash_mode keep `
    --flash_freq keep `
    --flash_size 16MB `
    0x0 $bootloader `
    0x8000 $partitions `
    0xe000 $bootApp0 `
    0x10000 $firmware

if ($LASTEXITCODE -ne 0) { throw "esptool merge_bin failed with exit code $LASTEXITCODE" }

$sizeBytes = (Get-Item $outBin).Length
$sha256    = (Get-FileHash -Algorithm SHA256 -Path $outBin).Hash.ToLower()
$today     = (Get-Date).ToString("yyyy-MM-dd")

$manifestPath = Join-Path $outDir "manifest.json"
$manifest = [ordered]@{
    device   = "MeowKit-S3 (ESP32-S3-WROOM-1-N16R8)"
    updated  = $today
    releases = @(
        [ordered]@{
            id      = "darkcyfr-$safeVer"
            name    = $ReleaseName
            version = $Version
            date    = $today
            file    = $binName
            offset  = "0x0"
            size    = $sizeBytes
            sha256  = $sha256
            notes   = $Notes
        }
    )
}

$manifest | ConvertTo-Json -Depth 5 | Set-Content -Path $manifestPath -Encoding UTF8

Write-Host "[+] Exported : $binName ($([math]::Round($sizeBytes / 1MB, 2)) MB)" -ForegroundColor Green
Write-Host "[+] SHA-256  : $sha256" -ForegroundColor Green
Write-Host "[+] Manifest : $manifestPath" -ForegroundColor Green

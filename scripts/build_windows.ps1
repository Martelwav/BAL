# Compilation complète + tests + installeur sous Windows.
# Prérequis : Visual Studio 2022 (C++), CMake, Git, Inno Setup 6 (winget install JRSoftware.InnoSetup)
# Usage (PowerShell) :  .\scripts\build_windows.ps1            (ASIO téléchargé automatiquement si possible)
#                       .\scripts\build_windows.ps1 -AsioSdk C:\sdk\asiosdk
param([string]$AsioSdk = "")
$ErrorActionPreference = "Stop"
Set-Location (Join-Path $PSScriptRoot "..")
$version = (Select-String -Path CMakeLists.txt -Pattern 'project\(BAL VERSION ([0-9.]+)').Matches[0].Groups[1].Value

if ($AsioSdk -eq "") {
    $AsioSdk = Join-Path $PWD "deps\asiosdk"
    if (-not (Test-Path $AsioSdk)) {
        Write-Host "Téléchargement du SDK ASIO (GPLv3)…"
        New-Item -ItemType Directory -Force -Path deps | Out-Null
        git clone --depth 1 https://github.com/jcelerier/asio-2 $AsioSdk
        if ($LASTEXITCODE -ne 0) { try {
            Invoke-WebRequest -Uri "https://www.steinberg.net/asiosdk" -OutFile deps\asiosdk.zip
            Expand-Archive deps\asiosdk.zip -DestinationPath $AsioSdk -Force
        } catch {
            try { git clone --depth 1 https://codeberg.org/rubiefawn/asiosdk $AsioSdk } catch { Write-Warning "SDK ASIO indisponible : BAL sera compilé sans ASIO (WASAPI/DirectSound restent disponibles)." }
        } }
    }
}

cmake -B build -G "Visual Studio 17 2022" -A x64 -DBAL_ASIO_SDK_DIR="$AsioSdk"
cmake --build build --config Release --parallel
& .\build\BALTests_artefacts\Release\BALTests.exe
if ($LASTEXITCODE -ne 0) { throw "Tests en échec" }

$iscc = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
if (-not (Test-Path $iscc)) { $iscc = "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe" }
& $iscc "/DAppVersion=$version" "/DBuildDir=$PWD\build\BAL_artefacts\Release" installer\windows\BAL.iss
Write-Host "Installeur : dist\BAL-$version-Windows-x64-Setup.exe"

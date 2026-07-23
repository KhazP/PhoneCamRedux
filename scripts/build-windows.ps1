# scripts/build-windows.ps1
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

Write-Host "=========================================================" -ForegroundColor Cyan
Write-Host " Building PhoneCamRedux Windows Binaries & Virtual Camera" -ForegroundColor Cyan
Write-Host "=========================================================" -ForegroundColor Cyan

$RepoRoot = Resolve-Path "$PSScriptRoot\.."
$DesktopWinDir = Join-Path $RepoRoot "desktop\windows"
$BuildDir = Join-Path $DesktopWinDir "build"

if (-not (Test-Path $BuildDir)) {
    New-Item -ItemType Directory -Path $BuildDir | Out-Null
}

Push-Location $BuildDir
try {
    Write-Host "[1/3] Running CMake configuration..." -ForegroundColor Yellow
    cmake -G "Visual Studio 17 2022" -A x64 ..
    if ($LASTEXITCODE -ne 0) {
        throw "CMake configuration failed with exit code $LASTEXITCODE"
    }

    Write-Host "[2/3] Building Release targets (phonecam-receiver, phonecam-mf-source, phonecam-mf-verify)..." -ForegroundColor Yellow
    cmake --build . --config Release
    if ($LASTEXITCODE -ne 0) {
        throw "CMake build failed with exit code $LASTEXITCODE"
    }

    $ReleaseBinDir = Join-Path $BuildDir "Release"
    Write-Host "[3/3] Build succeeded! Artifacts available in: $ReleaseBinDir" -ForegroundColor Green
    Get-ChildItem -Path $ReleaseBinDir | Where-Object { $_.Extension -eq ".exe" -or $_.Extension -eq ".dll" } | ForEach-Object {
        Write-Host "  - $($_.Name) ($($_.Length) bytes)" -ForegroundColor Gray
    }
}
finally {
    Pop-Location
}

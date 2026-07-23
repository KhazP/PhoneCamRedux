# scripts/test-mf-synthetic.ps1
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

Write-Host "=========================================================" -ForegroundColor Cyan
Write-Host " Testing Media Foundation Virtual Camera (Synthetic Mode)" -ForegroundColor Cyan
Write-Host "=========================================================" -ForegroundColor Cyan

$RepoRoot = Resolve-Path "$PSScriptRoot\.."
$ReleaseDir = Join-Path $RepoRoot "desktop\windows\build\Release"
$VerifierExe = Join-Path $ReleaseDir "phonecam-camera-verifier.exe"

if (-not (Test-Path $VerifierExe)) {
    Write-Host "Verifier executable not found. Building..." -ForegroundColor Yellow
    & "$PSScriptRoot\build-windows.ps1"
}

Write-Host "[1/2] Ensuring camera registration..." -ForegroundColor Yellow
& "$PSScriptRoot\register-mf-camera.ps1"

Write-Host "[2/2] Running out-of-process verifier against synthetic placeholder stream..." -ForegroundColor Yellow
$OutDir = Join-Path $RepoRoot "artifacts\mf-synthetic-test"
& $VerifierExe --camera "PhoneCam Virtual Camera" --mode 1920x1080@30 --frames 120 --output $OutDir

if ($LASTEXITCODE -ne 0) {
    throw "Synthetic MF camera test failed with exit code $LASTEXITCODE"
}

Write-Host "Synthetic test passed! Results saved in $OutDir" -ForegroundColor Green

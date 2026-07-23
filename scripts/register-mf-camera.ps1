# scripts/register-mf-camera.ps1
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

Write-Host "=========================================================" -ForegroundColor Cyan
Write-Host " Registering PhoneCam Virtual Camera (Media Foundation)" -ForegroundColor Cyan
Write-Host "=========================================================" -ForegroundColor Cyan

$RepoRoot = Resolve-Path "$PSScriptRoot\.."
$ReleaseDir = Join-Path $RepoRoot "desktop\windows\build\Release"
$ReceiverExe = Join-Path $ReleaseDir "phonecam-receiver.exe"

if (-not (Test-Path $ReceiverExe)) {
    Write-Host "Binaries not found. Running build-windows.ps1 first..." -ForegroundColor Yellow
    & "$PSScriptRoot\build-windows.ps1"
}

Write-Host "Registering Media Foundation Virtual Camera..." -ForegroundColor Yellow
& $ReceiverExe --install-virtual-camera
if ($LASTEXITCODE -ne 0) {
    throw "Registration failed with exit code $LASTEXITCODE"
}

Write-Host "Virtual camera registered successfully!" -ForegroundColor Green

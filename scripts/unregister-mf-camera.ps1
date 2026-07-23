# scripts/unregister-mf-camera.ps1
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

Write-Host "=========================================================" -ForegroundColor Cyan
Write-Host " Unregistering PhoneCam Virtual Camera" -ForegroundColor Cyan
Write-Host "=========================================================" -ForegroundColor Cyan

$RepoRoot = Resolve-Path "$PSScriptRoot\.."
$ReleaseDir = Join-Path $RepoRoot "desktop\windows\build\Release"
$ReceiverExe = Join-Path $ReleaseDir "phonecam-receiver.exe"

if (Test-Path $ReceiverExe) {
    Write-Host "Unregistering Media Foundation Virtual Camera..." -ForegroundColor Yellow
    & $ReceiverExe --remove-virtual-camera
} else {
    Write-Host "phonecam-receiver.exe not found. Cleaning up HKLM / HKCU registry manually..." -ForegroundColor Yellow
    reg delete "HKLM\SOFTWARE\Classes\CLSID\{1BF2F2F1-5C41-4C0B-B53B-B606627B60F3}" /f 2>$null
    reg delete "HKCU\Software\Classes\CLSID\{1BF2F2F1-5C41-4C0B-B53B-B606627B60F3}" /f 2>$null
}

Write-Host "Unregistration complete." -ForegroundColor Green

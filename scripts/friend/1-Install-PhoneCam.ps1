# 1-Install-PhoneCam.ps1
#
# Registers the "PhoneCam Virtual Camera" with Windows so apps like Windows Camera,
# Discord, Zoom, OBS, Teams, etc. can select it as a webcam.
#
# WHAT IT DOES:
#   * Copies phonecam-mf-source.dll into C:\ProgramData\PhoneCam (a stable location
#     the Windows Frame Server, running in Session 0, is allowed to load).
#   * Registers the Media Foundation virtual-camera COM object.
#   * Runs a quick out-of-process self-check to confirm Windows can see it.
#
# You only need to run this ONCE per PC. Right-click -> "Run with PowerShell",
# or run it from an elevated PowerShell window. It will prompt for admin (UAC).

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$receiver = Join-Path $here "phonecam-receiver.exe"

if (-not (Test-Path $receiver)) {
    Write-Host "ERROR: phonecam-receiver.exe not found next to this script." -ForegroundColor Red
    Write-Host "Make sure you unzipped the whole folder and are running this from inside it." -ForegroundColor Red
    Read-Host "Press Enter to exit"
    exit 1
}

Write-Host "Registering PhoneCam Virtual Camera (a UAC prompt will appear)..." -ForegroundColor Cyan
& $receiver --install-virtual-camera
$code = $LASTEXITCODE

Write-Host ""
if ($code -eq 0) {
    Write-Host "SUCCESS - 'PhoneCam Virtual Camera' is registered and verified." -ForegroundColor Green
    Write-Host "Next: run 2-Start-PhoneCam.ps1 to bring your phone's video in." -ForegroundColor Green
} else {
    Write-Host "Registration reported a problem (exit code $code)." -ForegroundColor Yellow
    Write-Host "This is often just the Frame Server warming up. Try running 2-Start-PhoneCam.ps1" -ForegroundColor Yellow
    Write-Host "and opening the Windows Camera app; if video appears, you are fine." -ForegroundColor Yellow
}
Read-Host "Press Enter to exit"

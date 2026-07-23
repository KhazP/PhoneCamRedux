# 3-Uninstall-PhoneCam.ps1
#
# Removes the "PhoneCam Virtual Camera" from Windows and unregisters the COM object.
# Run this if you want to cleanly remove PhoneCam. Requires admin (UAC prompt).

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$receiver = Join-Path $here "phonecam-receiver.exe"

if (-not (Test-Path $receiver)) {
    Write-Host "ERROR: phonecam-receiver.exe not found next to this script." -ForegroundColor Red
    Read-Host "Press Enter to exit"; exit 1
}

Write-Host "Removing PhoneCam Virtual Camera (a UAC prompt may appear)..." -ForegroundColor Cyan
& $receiver --remove-virtual-camera
Write-Host ""
Write-Host "Done. You can delete this folder now if you like." -ForegroundColor Green
Read-Host "Press Enter to exit"

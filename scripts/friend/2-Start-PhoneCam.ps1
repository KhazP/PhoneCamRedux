# 2-Start-PhoneCam.ps1
#
# Brings your phone's live video into the "PhoneCam Virtual Camera" over Wi-Fi.
# NO USB cable and NO Android tools needed - it finds the phone automatically.
#
# HOW TO USE:
#   1. Put the phone and this PC on the SAME Wi-Fi network.
#   2. On the phone, open the PhoneCam app and tap START.
#   3. Run this script (right-click -> "Run with PowerShell"; it will ask for admin).
#   4. When it says it is streaming, open Windows Camera / Discord / Zoom and pick
#      "PhoneCam Virtual Camera".
#   5. Press Ctrl+C in this window to stop.
#
# Options (usually leave the defaults):
#   -Width 1920 -Height 1080 -Fps 60   (1080p60; pass -Fps 30 for the 30fps path)

param(
  [int]$Width = 1920,
  [int]$Height = 1080,
  [int]$Fps = 60,
  [int]$DiscoverSeconds = 15
)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$receiver = Join-Path $here "phonecam-receiver.exe"

# Re-launch elevated if we are not admin (the receiver needs to create the shared
# Global\ memory ring that the Windows Frame Server reads from).
$isAdmin = ([Security.Principal.WindowsPrincipal] `
    [Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Write-Host "Requesting administrator rights (needed for the shared video buffer)..." -ForegroundColor Cyan
    $psi = "-ExecutionPolicy Bypass -File `"$PSCommandPath`" -Width $Width -Height $Height -Fps $Fps -DiscoverSeconds $DiscoverSeconds"
    Start-Process powershell -Verb RunAs -ArgumentList $psi
    exit
}

if (-not (Test-Path $receiver)) {
    Write-Host "ERROR: phonecam-receiver.exe not found next to this script." -ForegroundColor Red
    Read-Host "Press Enter to exit"; exit 1
}

# Allow the receiver through the Windows firewall (first run only).
try {
  if (-not (Get-NetFirewallRule -DisplayName "PhoneCam Receiver" -ErrorAction SilentlyContinue)) {
    New-NetFirewallRule -DisplayName "PhoneCam Receiver" -Direction Inbound `
        -Program $receiver -Action Allow -Profile Any | Out-Null
  }
} catch { Write-Host "(Could not add firewall rule automatically - allow it if Windows asks.)" -ForegroundColor DarkYellow }

Write-Host ""
Write-Host "Make sure the PhoneCam app is OPEN and you tapped START on the phone." -ForegroundColor Green
Write-Host "Searching the Wi-Fi network for your phone (up to $DiscoverSeconds s)..." -ForegroundColor Green
Write-Host "Then open Windows Camera / Discord and pick 'PhoneCam Virtual Camera'." -ForegroundColor Green
Write-Host "Press Ctrl+C to stop.`n" -ForegroundColor Green

& $receiver --discover --discover-seconds $DiscoverSeconds --udp `
    --width $Width --height $Height --fps $Fps --virtual-camera

# Launch-PhoneCam.ps1 - installed alongside phonecam-receiver.exe.
# Started by the "Start PhoneCam" Start-Menu shortcut. Self-elevates (the receiver
# must create the Global\ shared-memory ring the Windows Frame Server reads), finds
# the phone on Wi-Fi automatically, and streams into the PhoneCam Virtual Camera.

param(
  [int]$Width = 1920,
  [int]$Height = 1080,
  [int]$Fps = 60,
  [int]$DiscoverSeconds = 15
)

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$receiver = Join-Path $here "phonecam-receiver.exe"

$isAdmin = ([Security.Principal.WindowsPrincipal] `
    [Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    $a = "-ExecutionPolicy Bypass -File `"$PSCommandPath`" -Width $Width -Height $Height -Fps $Fps -DiscoverSeconds $DiscoverSeconds"
    Start-Process powershell -Verb RunAs -ArgumentList $a
    exit
}

if (-not (Test-Path $receiver)) {
    Write-Host "phonecam-receiver.exe not found. Reinstall PhoneCam." -ForegroundColor Red
    Read-Host "Press Enter to exit"; exit 1
}

Write-Host "================ PhoneCam ================" -ForegroundColor Cyan
Write-Host "1. On the phone: open PhoneCam and tap START." -ForegroundColor Green
Write-Host "2. Wait for 'streaming', then open Windows Camera / Discord / Zoom" -ForegroundColor Green
Write-Host "   and pick 'PhoneCam Virtual Camera'." -ForegroundColor Green
Write-Host "3. Press Ctrl+C here to stop." -ForegroundColor Green
Write-Host "=========================================" -ForegroundColor Cyan
Write-Host ""

& $receiver --discover --discover-seconds $DiscoverSeconds --udp `
    --width $Width --height $Height --fps $Fps --virtual-camera

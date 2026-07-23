# scripts/start-phone-camera.ps1
#
# Bring the PhoneCam virtual camera LIVE from the phone and leave it running, so you
# can open Windows Camera / Discord / Zoom and select "PhoneCam Virtual Camera".
#
#   Android app --HEVC/UDP--> phonecam-receiver (--connect) --> IPC --> MF source --> consumer
#
# Run from an ELEVATED shell (the receiver creates the Global\ IPC ring). Ctrl+C stops.

param(
  [string]$AdbTarget = "",
  [int]$Width = 1920,
  [int]$Height = 1080,
  [int]$Fps = 60,          # 60fps works via the fixed [120,120] high-speed session
                            # (delivers ~55-58fps). Pass -Fps 30 for the normal-session path.
  [string]$Transport = "udp"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$PackageName = "com.phonecam"; $MainActivity = "com.phonecam.RtspMainActivity"

$isAdmin = ([System.Security.Principal.WindowsPrincipal] `
    [System.Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [System.Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) { throw "Run elevated: the receiver must create the Global\ IPC ring." }

$AdbPath = "$env:LOCALAPPDATA\Android\Sdk\platform-tools"
if (Test-Path (Join-Path $AdbPath "adb.exe")) { $env:PATH = "$AdbPath;$env:PATH" }
if (-not (Get-Command adb -ErrorAction SilentlyContinue)) { throw "adb not found." }

function Invoke-Adb {
  param([Parameter(ValueFromRemainingArguments = $true)] [string[]]$Args)
  $prev = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
  try { $out = & adb @Args 2>&1 | Out-String } finally { $ErrorActionPreference = $prev }
  return $out
}

$RepoRoot   = Resolve-Path "$PSScriptRoot\.."
$ReceiverExe= Join-Path $RepoRoot "desktop\windows\build\Release\phonecam-receiver.exe"
if (-not (Test-Path $ReceiverExe)) { throw "Build first: scripts\build-windows.ps1" }

if ($AdbTarget) { adb connect $AdbTarget | Out-Host }
$devLines = (adb devices | Select-String -Pattern "\tdevice$")
if (-not $devLines) { throw "No authorized ADB device." }
$serial = $null
foreach ($l in $devLines) { $s = ($l -split "\s+")[0]; if ($s -match "^\d{1,3}(\.\d{1,3}){3}:\d+$") { $serial = $s; break } }
if (-not $serial) { $serial = ($devLines[0] -split "\s+")[0] }

$phoneIp = $null
if ($serial -match "^(\d{1,3}(\.\d{1,3}){3}):\d+$") { $phoneIp = $Matches[1] }
else { $r = Invoke-Adb -s $serial shell ip -f inet addr show wlan0; if ($r -match "inet\s+(\d{1,3}(\.\d{1,3}){3})") { $phoneIp = $Matches[1] } }
if (-not $phoneIp) { throw "Could not determine phone IP; pass -AdbTarget <ip>:<port>." }

Write-Host "Phone: $serial ($phoneIp)  Mode: ${Width}x${Height}@${Fps} $Transport" -ForegroundColor Cyan
# Kill any stale receiver first: two receivers collide on UDP media port 5004, which
# leaves the new one stuck at "connecting - 0 frames".
$stale = Get-Process phonecam-receiver -ErrorAction SilentlyContinue
if ($stale) {
  Write-Host "Stopping $($stale.Count) stale receiver process(es)..." -ForegroundColor DarkYellow
  $stale | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Seconds 2
}

Invoke-Adb -s $serial shell pm grant --user 0 $PackageName android.permission.CAMERA | Out-Null
# NOTE: do NOT force-stop the app. am start just brings it to the foreground (or
# launches it if closed). Repeatedly force-stopping a running app wedges the Camera2
# HAL (Connection timed out -110). Killing only the stale RECEIVER above is enough.
Invoke-Adb -s $serial shell am start --user 0 -n "$PackageName/$MainActivity" | Out-Host
Start-Sleep -Seconds 3

try {
  if (-not (Get-NetFirewallRule -DisplayName "PhoneCam Receiver" -ErrorAction SilentlyContinue)) {
    New-NetFirewallRule -DisplayName "PhoneCam Receiver" -Direction Inbound -Program $ReceiverExe -Action Allow -Profile Any | Out-Null
  }
} catch { Write-Host "(firewall rule skipped)" -ForegroundColor DarkYellow }

$tf = if ($Transport -eq "tcp") { "--tcp" } else { "--udp" }
Write-Host "`nStarting receiver. Open Windows Camera / Discord and pick 'PhoneCam Virtual Camera'." -ForegroundColor Green
Write-Host "Press Ctrl+C here to stop.`n" -ForegroundColor Green

# Foreground so its logs are visible and Ctrl+C cleanly stops it.
& $ReceiverExe --connect $phoneIp $tf --width $Width --height $Height --fps $Fps --virtual-camera

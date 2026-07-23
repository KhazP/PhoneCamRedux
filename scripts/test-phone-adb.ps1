# scripts/test-phone-adb.ps1
#
# Live-phone end-to-end test:
#   Android app (com.phonecam) -- HEVC/UDP --> phonecam-receiver.exe (--connect)
#     -> HW decode -> BGRA -> IPC ring -> MF virtual-camera source
#       -> Frame Server -> out-of-process verifier / consumer.
#
# The phone AUTO-STARTS: the desktop --connect handshake sends connect+start+pli on
# UDP 47822, and the app's control listener (armed in onCreate) begins encoding and
# streams media back to this PC on UDP 5004. No physical tap required, as long as the
# CAMERA permission is granted and the app is in the foreground.
#
# MUST be run from an ELEVATED shell: the receiver creates the Global\ IPC ring
# (needs SeCreateGlobalPrivilege) that the Session-0 Frame Server source reads.

param(
  [string]$AdbTarget = "",                 # e.g. 192.168.1.220:34707; empty = auto-detect first wireless device
  [int]$Width = 1920,
  [int]$Height = 1080,
  [int]$Fps = 30,
  [string]$Transport = "udp",              # udp | tcp
  [int]$Frames = 300,
  [int]$WarmupSeconds = 5
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$PackageName  = "com.phonecam"
$MainActivity = "com.phonecam.RtspMainActivity"

Write-Host "=========================================================" -ForegroundColor Cyan
Write-Host " PhoneCam Live-Phone End-to-End Test (ADB)" -ForegroundColor Cyan
Write-Host "=========================================================" -ForegroundColor Cyan

# --- Elevation check (required for Global\ IPC ring) ---
$isAdmin = ([System.Security.Principal.WindowsPrincipal] `
    [System.Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [System.Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
  throw "Run this script from an ELEVATED PowerShell. Without admin the receiver cannot create the Global\ IPC ring and consumers will only see the placeholder."
}

# --- Locate adb ---
$AdbPath = "$env:LOCALAPPDATA\Android\Sdk\platform-tools"
if (Test-Path (Join-Path $AdbPath "adb.exe")) { $env:PATH = "$AdbPath;$env:PATH" }
if (-not (Get-Command adb -ErrorAction SilentlyContinue)) { throw "adb not found. Install Android platform-tools." }

# Run adb and return combined stdout+stderr as a string WITHOUT letting a native
# stderr write terminate the script. Samsung devices emit a benign
# "SecurityException: ... user 150" (Secure Folder) on pm/am calls; under
# $ErrorActionPreference='Stop' that would otherwise abort the run.
function Invoke-Adb {
  param([Parameter(ValueFromRemainingArguments = $true)] [string[]]$Args)
  $prev = $ErrorActionPreference
  $ErrorActionPreference = 'Continue'
  try { $out = & adb @Args 2>&1 | Out-String } finally { $ErrorActionPreference = $prev }
  return $out
}

$RepoRoot    = Resolve-Path "$PSScriptRoot\.."
$ReleaseDir  = Join-Path $RepoRoot "desktop\windows\build\Release"
$ReceiverExe = Join-Path $ReleaseDir "phonecam-receiver.exe"
$VerifierExe = Join-Path $ReleaseDir "phonecam-camera-verifier.exe"
$ApkPath     = Join-Path $RepoRoot "android\app\build\outputs\apk\debug\app-debug.apk"
$SourceLog   = "C:\ProgramData\PhoneCam\phonecam_mf_source.log"
$OutDir      = Join-Path $RepoRoot "artifacts\adb-phone-test"
$RxStdout    = Join-Path $OutDir "receiver_stdout.log"
$RxStderr    = Join-Path $OutDir "receiver_stderr.log"
$LogcatFile  = Join-Path $OutDir "phone_logcat.log"

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
if (-not (Test-Path $ReceiverExe) -or -not (Test-Path $VerifierExe)) {
  throw "Windows binaries missing. Build first: scripts\build-windows.ps1"
}

# --- [1] Connect + detect device ---
Write-Host "[1/8] Detecting phone via ADB..." -ForegroundColor Yellow
if ($AdbTarget) { adb connect $AdbTarget | Out-Host }
$devLines = (adb devices | Select-String -Pattern "\tdevice$")
if (-not $devLines) { throw "No authorized ADB device. Connect the phone (wireless: 'adb connect <ip>:<port>') and accept the RSA prompt." }
# Prefer a wireless (ip:port) transport: it yields the phone's LAN IP directly and
# avoids the Samsung multi-user "user 150" SecurityException seen on the USB serial.
$serial = $null
foreach ($l in $devLines) {
  $s = ($l -split "\s+")[0]
  if ($s -match "^\d{1,3}(\.\d{1,3}){3}:\d+$") { $serial = $s; break }
}
if (-not $serial) { $serial = ($devLines[0] -split "\s+")[0] }
Write-Host "      device: $serial" -ForegroundColor Gray

# --- Phone IP: wireless serial is ip:port; otherwise ask the phone ---
$phoneIp = $null
if ($serial -match "^(\d{1,3}(\.\d{1,3}){3}):\d+$") {
  $phoneIp = $Matches[1]
} else {
  $ipRoute = adb -s $serial shell ip -f inet addr show wlan0 2>$null | Out-String
  if ($ipRoute -match "inet\s+(\d{1,3}(\.\d{1,3}){3})") { $phoneIp = $Matches[1] }
}
if (-not $phoneIp) { throw "Could not determine phone IP. Pass -AdbTarget <ip>:<port>." }
Write-Host "      phone IP: $phoneIp" -ForegroundColor Gray

# --- [2] Ensure app installed (scope to primary user 0 to dodge Secure-Folder user 150) ---
Write-Host "[2/8] Ensuring app is installed..." -ForegroundColor Yellow
$pkgList = Invoke-Adb -s $serial shell pm list packages --user 0 $PackageName
if ($pkgList -notmatch [regex]::Escape($PackageName)) {
  if (-not (Test-Path $ApkPath)) { throw "App not installed and APK missing at $ApkPath. Build it: android\gradlew assembleDebug" }
  Write-Host "      installing $ApkPath ..." -ForegroundColor Gray
  Invoke-Adb -s $serial install -r $ApkPath | Out-Host
} else { Write-Host "      already installed (user 0)." -ForegroundColor Gray }

# --- [3] Grant camera permission ---
Write-Host "[3/8] Granting CAMERA permission..." -ForegroundColor Yellow
Invoke-Adb -s $serial shell pm grant --user 0 $PackageName android.permission.CAMERA | Out-Null

# --- [4] Launch app (arms control listener on UDP 47822) ---
Write-Host "[4/8] Launching app foreground..." -ForegroundColor Yellow
Invoke-Adb -s $serial shell am start --user 0 -n "$PackageName/$MainActivity" | Out-Host
Start-Sleep -Seconds 3

# --- [5] Firewall (best effort) + start logcat capture ---
Write-Host "[5/8] Ensuring inbound firewall rule for receiver (UDP media)..." -ForegroundColor Yellow
try {
  if (-not (Get-NetFirewallRule -DisplayName "PhoneCam Receiver" -ErrorAction SilentlyContinue)) {
    New-NetFirewallRule -DisplayName "PhoneCam Receiver" -Direction Inbound -Program $ReceiverExe `
      -Action Allow -Profile Any -ErrorAction Stop | Out-Null
  }
} catch { Write-Host "      (firewall rule skipped: $($_.Exception.Message))" -ForegroundColor DarkYellow }

Invoke-Adb -s $serial logcat -c | Out-Null
$logcatProc = Start-Process -FilePath "adb" -ArgumentList "-s $serial logcat -v time" `
  -PassThru -NoNewWindow -RedirectStandardOutput $LogcatFile

# --- Mark source-log position to prove live frames later ---
$logStartLen = 0
if (Test-Path $SourceLog) { $logStartLen = (Get-Item $SourceLog).Length }

# --- [6] Start receiver with the phone as source ---
Write-Host "[6/8] Starting receiver: --connect $phoneIp ($Transport ${Width}x${Height}@${Fps})..." -ForegroundColor Yellow
$transportFlag = if ($Transport -eq "tcp") { "--tcp" } else { "--udp" }
$rxArgs = "--connect $phoneIp $transportFlag --width $Width --height $Height --fps $Fps --virtual-camera --no-preview"
$rx = Start-Process -FilePath $ReceiverExe -ArgumentList $rxArgs -PassThru -NoNewWindow `
  -RedirectStandardOutput $RxStdout -RedirectStandardError $RxStderr

try {
  Start-Sleep -Seconds $WarmupSeconds
  if ($rx.HasExited) {
    Write-Host "RECEIVER EXITED EARLY (code $($rx.ExitCode)). stderr:" -ForegroundColor Red
    if (Test-Path $RxStderr) { Get-Content $RxStderr | Select-Object -Last 20 }
    throw "Receiver did not stay alive -- check --connect target / firewall / phone streaming."
  }
  Write-Host "      receiver alive (PID $($rx.Id))." -ForegroundColor Gray

  # --- [7] Verify frames reach the consumer out-of-process ---
  Write-Host "[7/8] Verifying $Frames frames via Frame Server..." -ForegroundColor Yellow
  & $VerifierExe --camera "PhoneCam Virtual Camera" --mode "${Width}x${Height}@${Fps}" --frames $Frames --output $OutDir
  $verExit = $LASTEXITCODE
  if ($verExit -ne 0) { throw "Verifier failed (exit=$verExit). See $OutDir\results.json" }

  # --- [8] Prove the frames were LIVE phone frames, not placeholder ---
  Write-Host "[8/8] Confirming live phone frames (realFrame=YES) + decoder init..." -ForegroundColor Yellow
  $realYes = 0
  if (Test-Path $SourceLog) {
    $fs = [System.IO.File]::Open($SourceLog, 'Open', 'Read', 'ReadWrite')
    try { $fs.Seek($logStartLen, 'Begin') | Out-Null; $sr = New-Object System.IO.StreamReader($fs); $new = $sr.ReadToEnd(); $sr.Close() }
    finally { $fs.Close() }
    $realYes = ([regex]::Matches($new, "realFrame=YES")).Count
  }
  $decoderInit = $false
  if (Test-Path $RxStdout) {
    $rxOut = Get-Content $RxStdout -Raw
    if ($rxOut -match "decode|MediaCodec|HEVC|D3D11VA|first frame|resolution") { $decoderInit = $true }
  }
  Write-Host "      realFrame=YES lines: $realYes" -ForegroundColor Gray
  Write-Host "      receiver decode activity: $decoderInit" -ForegroundColor Gray

  if ($realYes -lt 1) {
    throw "Verifier got frames but source log shows NO realFrame=YES -> consumer saw placeholder, phone frames did NOT reach the ring. Check receiver logs ($RxStdout) and logcat ($LogcatFile)."
  }

  Write-Host "`nLIVE-PHONE PASS: phone -> receiver -> IPC -> MF source -> verifier confirmed." -ForegroundColor Green
  Write-Host "  Results:  $OutDir\results.json"
  Write-Host "  Receiver: $RxStdout"
  Write-Host "  Logcat:   $LogcatFile"
}
finally {
  if ($rx -and -not $rx.HasExited) { Stop-Process -Id $rx.Id -Force -ErrorAction SilentlyContinue }
  if ($logcatProc -and -not $logcatProc.HasExited) { Stop-Process -Id $logcatProc.Id -Force -ErrorAction SilentlyContinue }
}

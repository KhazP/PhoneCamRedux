# scripts/reset-camera.ps1
#
# Full clean reset of the PhoneCam virtual camera. Use when driver code changed but
# consumers (Windows Camera/Discord) still behave as before -- Frame Server caches the
# loaded source DLL in a long-lived svchost, so registry/attribute changes don't take
# effect until the service is bounced.
#
# Steps: purge legacy DirectShow Softcam ghost -> unregister MF vcam -> stop Frame
# Server (unloads cached DLL) -> re-register (redeploys fixed DLL + fresh sensor group).
#
# Run ELEVATED.

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$isAdmin = ([System.Security.Principal.WindowsPrincipal] `
    [System.Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [System.Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) { throw "Run elevated." }

$RepoRoot    = Resolve-Path "$PSScriptRoot\.."
$ReleaseDir  = Join-Path $RepoRoot "desktop\windows\build\Release"
$ReceiverExe = Join-Path $ReleaseDir "phonecam-receiver.exe"

Write-Host "[1/5] Purging legacy DirectShow Softcam / UnityCapture ghost filters..." -ForegroundColor Yellow
try { & $ReceiverExe --remove-legacy-directshow-softcam; Write-Host "      purge exit=$LASTEXITCODE" -ForegroundColor Gray }
catch { Write-Host "      (purge skipped: $($_.Exception.Message))" -ForegroundColor DarkYellow }

Write-Host "[2/5] Unregistering existing MF virtual camera..." -ForegroundColor Yellow
try { & "$PSScriptRoot\unregister-mf-camera.ps1" } catch { Write-Host "      (unregister: $($_.Exception.Message))" -ForegroundColor DarkYellow }

Write-Host "[3/5] Stopping Frame Server services (drops cached source DLL)..." -ForegroundColor Yellow
foreach ($svc in @("FrameServerMonitor","FrameServer")) {
  try {
    $s = Get-Service -Name $svc -ErrorAction Stop
    if ($s.Status -ne 'Stopped') { Stop-Service -Name $svc -Force -ErrorAction Stop; Write-Host "      stopped $svc" -ForegroundColor Gray }
    else { Write-Host "      $svc already stopped" -ForegroundColor Gray }
  } catch { Write-Host "      ($svc : $($_.Exception.Message))" -ForegroundColor DarkYellow }
}
Start-Sleep -Seconds 2

Write-Host "[4/5] Confirming cached source DLL is unloaded..." -ForegroundColor Yellow
$deployed = "C:\ProgramData\PhoneCam\phonecam-mf-source.dll"
try {
  $fs = [System.IO.File]::Open($deployed,'Open','ReadWrite','None'); $fs.Close()
  Write-Host "      DLL not locked - Frame Server released it." -ForegroundColor Gray
} catch { Write-Host "      NOTE: DLL still locked; a reboot may be needed to fully clear the cache." -ForegroundColor DarkYellow }

Write-Host "[5/5] Re-registering (redeploys fixed DLL + regenerates sensor group)..." -ForegroundColor Yellow
& "$PSScriptRoot\register-mf-camera.ps1"

Write-Host "`nReset complete. Now open Windows Camera (expect the placeholder, not 0xC00DABE7)." -ForegroundColor Green
Write-Host "Then run scripts\start-phone-camera.ps1 for live phone video." -ForegroundColor Green

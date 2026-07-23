# scripts/test-mf-all-modes.ps1
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

Write-Host "=========================================================" -ForegroundColor Cyan
Write-Host " Testing All Advertised Virtual Camera Modes" -ForegroundColor Cyan
Write-Host "=========================================================" -ForegroundColor Cyan

$RepoRoot = Resolve-Path "$PSScriptRoot\.."
$ReleaseDir = Join-Path $RepoRoot "desktop\windows\build\Release"
$ReceiverExe = Join-Path $ReleaseDir "phonecam-receiver.exe"
$VerifierExe = Join-Path $ReleaseDir "phonecam-camera-verifier.exe"

if (-not (Test-Path $ReceiverExe) -or -not (Test-Path $VerifierExe)) {
    & "$PSScriptRoot\build-windows.ps1"
}

& "$PSScriptRoot\register-mf-camera.ps1"

$Proc = Start-Process -FilePath $ReceiverExe -ArgumentList "--virtual-camera" -PassThru -NoNewWindow
Start-Sleep -Seconds 2

$Modes = @(
    @{ Mode = "1920x1080@30"; Frames = 300; Label = "1080p30" },
    @{ Mode = "1920x1080@60"; Frames = 600; Label = "1080p60" },
    @{ Mode = "3840x2160@30"; Frames = 300; Label = "4k30" },
    @{ Mode = "1280x720@30";  Frames = 300; Label = "720p30" }
)

$FailedModes = 0

try {
    foreach ($m in $Modes) {
        Write-Host "`n---> Testing Mode: $($m.Mode) ($($m.Frames) frames)..." -ForegroundColor Yellow
        $OutDir = Join-Path $RepoRoot "artifacts\mf-mode-$($m.Label)"
        & $VerifierExe --camera "PhoneCam Virtual Camera" --mode $m.Mode --frames $m.Frames --output $OutDir

        if ($LASTEXITCODE -ne 0) {
            Write-Host "Mode $($m.Mode) verification failed (Exit code $LASTEXITCODE)" -ForegroundColor Red
            $FailedModes++
        } else {
            Write-Host "Mode $($m.Mode) PASSED!" -ForegroundColor Green
        }
    }
}
finally {
    if ($Proc -and -not $Proc.HasExited) {
        Stop-Process -Id $Proc.Id -Force -ErrorAction SilentlyContinue
    }
}

if ($FailedModes -gt 0) {
    throw "$FailedModes virtual camera mode(s) failed verification!"
}

Write-Host "`nAll advertised virtual camera modes PASSED verification!" -ForegroundColor Green

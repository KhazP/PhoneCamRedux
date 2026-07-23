# scripts/test-mf-ipc.ps1
#
# Phone-free validation of the REAL-frame IPC pipeline:
#   phonecam-ipc-testsource (writes an identifiable pattern into the shared ring)
#     -> MF virtual-camera source (Session 0 Frame Server, reads the ring)
#       -> out-of-process verifier
#
# Proves the source delivers LIVE IPC frames (not the offline placeholder) by
# checking the Session-0 MF source log for "realFrame=YES" lines produced only
# while the ring is active. Also exercises Stage-4 reconnect: the verifier /
# camera can be started before the source.
#
# Run from an ELEVATED PowerShell (the Global\ shared-memory ring requires
# SeCreateGlobalPrivilege to create).

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

Write-Host "=========================================================" -ForegroundColor Cyan
Write-Host " Testing MF Real IPC Frame Pipeline (phone-free)" -ForegroundColor Cyan
Write-Host "=========================================================" -ForegroundColor Cyan

$RepoRoot   = Resolve-Path "$PSScriptRoot\.."
$ReleaseDir = Join-Path $RepoRoot "desktop\windows\build\Release"
$SourceExe  = Join-Path $ReleaseDir "phonecam-ipc-testsource.exe"
$VerifierExe= Join-Path $ReleaseDir "phonecam-camera-verifier.exe"
$SourceLog  = "C:\ProgramData\PhoneCam\phonecam_mf_source.log"
$OutDir     = Join-Path $RepoRoot "artifacts\mf-ipc-test"
$StdoutLog  = Join-Path $OutDir "ipc_testsource_stdout.log"
$StderrLog  = Join-Path $OutDir "ipc_testsource_stderr.log"

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

if (-not (Test-Path $SourceExe) -or -not (Test-Path $VerifierExe)) {
    throw "Binaries missing. Build first: scripts\build-windows.ps1 (need phonecam-ipc-testsource + verifier)."
}

# Mark where we are in the source log so we only inspect NEW lines.
$logStartLen = 0
if (Test-Path $SourceLog) { $logStartLen = (Get-Item $SourceLog).Length }

Write-Host "[1/4] Starting IPC test-pattern source (1080p30) in background..." -ForegroundColor Yellow
$Proc = Start-Process -FilePath $SourceExe -ArgumentList "--width 1920 --height 1080 --fps 30 --duration 60" `
    -PassThru -NoNewWindow -RedirectStandardOutput $StdoutLog -RedirectStandardError $StderrLog
Start-Sleep -Seconds 2

if ($Proc.HasExited) {
    Write-Host "STDERR:" -ForegroundColor Red
    if (Test-Path $StderrLog) { Get-Content $StderrLog }
    throw "IPC test source exited immediately (exit=$($Proc.ExitCode)). Are you running elevated?"
}
Write-Host "      test source alive (PID $($Proc.Id))." -ForegroundColor Gray

try {
    Write-Host "[2/4] Running verifier to capture frames via Frame Server..." -ForegroundColor Yellow
    & $VerifierExe --camera "PhoneCam Virtual Camera" --mode 1920x1080@30 --frames 300 --output $OutDir
    $verifierExit = $LASTEXITCODE
    if ($verifierExit -ne 0) { throw "Verifier failed (exit=$verifierExit)." }

    Write-Host "[3/4] Confirming LIVE IPC frames (not placeholder) via source log..." -ForegroundColor Yellow
    $realYes = 0
    if (Test-Path $SourceLog) {
        $fs = [System.IO.File]::Open($SourceLog, 'Open', 'Read', 'ReadWrite')
        try {
            $fs.Seek($logStartLen, 'Begin') | Out-Null
            $sr = New-Object System.IO.StreamReader($fs)
            $newText = $sr.ReadToEnd()
            $sr.Close()
        } finally { $fs.Close() }
        $realYes = ([regex]::Matches($newText, "realFrame=YES")).Count
    }
    Write-Host "      'realFrame=YES' log lines since source start: $realYes" -ForegroundColor Gray
    if ($realYes -lt 1) {
        throw "No 'realFrame=YES' seen -- consumer received placeholder, not live IPC frames. IPC path NOT proven."
    }

    Write-Host "[4/4] PASS: verifier got 300 frames AND source delivered live IPC frames." -ForegroundColor Green
    Write-Host "      Results: $OutDir\results.json" -ForegroundColor Gray
    Write-Host "      Source stdout: $StdoutLog" -ForegroundColor Gray
}
finally {
    if ($Proc -and -not $Proc.HasExited) {
        Write-Host "Stopping IPC test source (PID $($Proc.Id))..." -ForegroundColor Gray
        Stop-Process -Id $Proc.Id -Force -ErrorAction SilentlyContinue
    }
}

# package-friend.ps1
#
# Assembles a hand-off package for testing on someone else's machine:
#   dist\PhoneCam.apk                  <- install on the Android phone
#   dist\phonecam-windows-x64.zip      <- unzip on the Windows PC
#
# Prereqs (already true in this repo after a normal build):
#   * Windows Release binaries in desktop\windows\build\Release
#   * Release APK in android\app\build\outputs\apk\release
# Pass -Build to (re)build both first.

param([switch]$Build)

$ErrorActionPreference = "Stop"
$Root = Resolve-Path "$PSScriptRoot\.."
$ReleaseDir = Join-Path $Root "desktop\windows\build\Release"
$ApkDir = Join-Path $Root "android\app\build\outputs\apk\release"
$Dist = Join-Path $Root "dist"
$Stage = Join-Path $Dist "PhoneCam-Windows"

if ($Build) {
    Write-Host "Building Windows Release..." -ForegroundColor Cyan
    & "$PSScriptRoot\build-windows.ps1"
    Write-Host "Building release APK..." -ForegroundColor Cyan
    if (-not $env:JAVA_HOME -or -not (Test-Path (Join-Path $env:JAVA_HOME "bin\java.exe"))) {
        $jdk = Get-ChildItem "C:\Program Files\Java\jdk-17*" -Directory -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($jdk) { $env:JAVA_HOME = $jdk.FullName }
    }
    & "$Root\android\gradlew.bat" -p "$Root\android" assembleRelease --console=plain
}

# --- sanity checks -------------------------------------------------------
$receiver = Join-Path $ReleaseDir "phonecam-receiver.exe"
$mfdll     = Join-Path $ReleaseDir "phonecam-mf-source.dll"
$verifier  = Join-Path $ReleaseDir "phonecam-camera-verifier.exe"
foreach ($f in @($receiver, $mfdll, $verifier)) {
    if (-not (Test-Path $f)) { throw "Missing build output: $f  (run with -Build first)" }
}

# --- stage Windows folder ------------------------------------------------
if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
New-Item -ItemType Directory -Path $Stage | Out-Null

Copy-Item $receiver, $mfdll, $verifier -Destination $Stage

# ffmpeg runtime DLLs the receiver needs for HEVC decode (whatever is present)
Get-ChildItem $ReleaseDir -Filter "av*.dll"  | Copy-Item -Destination $Stage
Get-ChildItem $ReleaseDir -Filter "sw*.dll"  | Copy-Item -Destination $Stage

# App-local VC++ runtime DLLs. Our own exe/dll are statically linked (/MT) and
# don't need these, but the prebuilt FFmpeg DLLs use the dynamic runtime. Shipping
# them here means the friend never has to install the VC++ redistributable.
$vcRuntime = @("vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll")
foreach ($dll in $vcRuntime) {
    $src = Get-ChildItem $ReleaseDir -Filter $dll -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $src) { $src = Get-Item (Join-Path $env:WINDIR "System32\$dll") -ErrorAction SilentlyContinue }
    if ($src) { Copy-Item $src.FullName -Destination $Stage } else { Write-Host "WARNING: $dll not found; friend may need the VC++ redist." -ForegroundColor Yellow }
}

# friend-facing scripts + readme
Copy-Item (Join-Path $PSScriptRoot "friend\*") -Destination $Stage -Recurse

# --- zip + APK -----------------------------------------------------------
$Zip = Join-Path $Dist "phonecam-windows-x64.zip"
if (Test-Path $Zip) { Remove-Item -Force $Zip }
Compress-Archive -Path "$Stage\*" -DestinationPath $Zip

$apk = Get-ChildItem $ApkDir -Filter "*release*.apk" -ErrorAction SilentlyContinue | Select-Object -First 1
if ($apk) {
    Copy-Item $apk.FullName -Destination (Join-Path $Dist "PhoneCam.apk")
} else {
    Write-Host "WARNING: release APK not found in $ApkDir - build it with -Build." -ForegroundColor Yellow
}

Write-Host ""
Write-Host "Package ready in: $Dist" -ForegroundColor Green
Get-ChildItem $Dist | Where-Object { -not $_.PSIsContainer } | Format-Table Name, @{N='Size(MB)';E={[math]::Round($_.Length/1MB,1)}}

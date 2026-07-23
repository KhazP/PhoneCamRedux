# package-windows.ps1 - Compiles Release build and packages phonecam-windows-x64.zip

$ErrorActionPreference = "Stop"
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RootDir = Split-Path -Parent $ScriptDir
Set-Location $RootDir

Write-Host "Configuring CMake Release build for Windows..."
cmake -B desktop/build -S desktop -DPHONECAM_TARGET=windows

Write-Host "Building desktop release targets..."
cmake --build desktop/build --config Release

$StageDir = "$RootDir/desktop/build/package_windows_stage"
if (Test-Path $StageDir) {
    Remove-Item -Recurse -Force $StageDir
}
New-Item -ItemType Directory -Path $StageDir | Out-Null

$ExePath = "$RootDir/desktop/build/windows/Release/phonecam-receiver.exe"
if (-not (Test-Path $ExePath)) {
    $ExePath = "$RootDir/desktop/build/Release/phonecam-receiver.exe"
}
if (Test-Path $ExePath) {
    Copy-Item $ExePath -Destination $StageDir
} else {
    Write-Error "phonecam-receiver.exe not found at expected path $ExePath"
}

# Copy softcam.dll if present
$SoftcamDll = "$RootDir/desktop/build/windows/Release/softcam.dll"
if (Test-Path $SoftcamDll) {
    Copy-Item $SoftcamDll -Destination $StageDir
}

# Copy README and license
if (Test-Path "$RootDir/README.md") {
    Copy-Item "$RootDir/README.md" -Destination $StageDir
}
if (Test-Path "$RootDir/LICENSE") {
    Copy-Item "$RootDir/LICENSE" -Destination $StageDir
}

# Copy helper scripts
if (Test-Path "$RootDir/desktop/windows/scripts/Install-PhoneCamFirewallRules.ps1") {
    Copy-Item "$RootDir/desktop/windows/scripts/Install-PhoneCamFirewallRules.ps1" -Destination $StageDir
}

$ZipPath = "$RootDir/phonecam-windows-x64.zip"
if (Test-Path $ZipPath) {
    Remove-Item -Force $ZipPath
}

Write-Host "Creating archive $ZipPath..."
Compress-Archive -Path "$StageDir/*" -DestinationPath $ZipPath

Write-Host "Windows packaging complete: $ZipPath"

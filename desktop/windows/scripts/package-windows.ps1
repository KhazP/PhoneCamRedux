# package-windows.ps1 - Compiles Release build and packages phonecam-windows-x64.zip

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RootDir = (Get-Item "$ScriptDir/../../..").FullName
Set-Location $RootDir

Write-Host "Configuring CMake Release build for Windows..."
cmake -B build/windows -S desktop

Write-Host "Building desktop release targets..."
cmake --build build/windows --config Release

$StageDir = "$RootDir/build/package_windows_stage"
if (Test-Path $StageDir) {
    Remove-Item -Recurse -Force $StageDir
}
New-Item -ItemType Directory -Path $StageDir | Out-Null

$ExePath = "$RootDir/build/windows/windows/Release/phonecam-receiver.exe"
if (-not (Test-Path $ExePath)) {
    $ExePath = "$RootDir/build/windows/Release/phonecam-receiver.exe"
}
if (-not (Test-Path $ExePath)) {
    $ExePath = "$RootDir/build/windows/windows/Release/phonecam-receiver.exe"
}

if (Test-Path $ExePath) {
    Copy-Item $ExePath -Destination $StageDir
    $BinDir = Split-Path -Parent $ExePath
    Write-Host "Copying runtime DLLs and helper binaries from $BinDir..."
    Get-ChildItem -Path $BinDir -Filter "*.dll" | Copy-Item -Destination $StageDir -Force
    Get-ChildItem -Path $BinDir -Filter "phonecam-camera-verifier.exe" | Copy-Item -Destination $StageDir -Force
} else {
    Write-Error "phonecam-receiver.exe not found at expected path $ExePath"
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

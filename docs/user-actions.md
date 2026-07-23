# PhoneCam macOS CMIO Extension Manual Signing, Installation & Verification Guide

This document outlines the exact, numbered, copy-pasteable steps required to manually sign, install, register, and verify the `PhoneCamCMIO` CoreMediaIO Virtual Camera Extension on macOS, including the host-extension IPC architecture and external video consumer verification.

---

## 1. Build the macOS Release Binaries

Build the macOS receiver application (`phonecam-receiver`) and `PhoneCamCMIO` System Extension bundle target using CMake:

```bash
cmake -B desktop/build -S desktop -DPHONECAM_TARGET=macos
cmake --build desktop/build --config Release
```

The compiled extension bundle and receiver executable will be located at:
- Extension bundle: `desktop/build/macos/Release/PhoneCamCMIO.systemextension` (or `desktop/build/macos/PhoneCamCMIO.systemextension`)
- Receiver app: `desktop/build/macos/Release/phonecam-receiver` (or `desktop/build/macos/phonecam-receiver`)

---

## 2. Codesigning Flow & Entitlements Specification

macOS System Extensions require explicit codesigning and entitlement declaration before macOS will allow loading.

### A. Local Development: Ad-Hoc Codesigning

For local testing without a paid Apple Developer Team ID:

1. Sign the CoreMediaIO system extension bundle using ad-hoc identity (`-`) and entitlements:
   ```bash
   codesign --force --deep --sign - --entitlements desktop/macos/PhoneCamCMIO.entitlements "desktop/build/macos/Release/PhoneCamCMIO.systemextension"
   ```

2. Sign the `phonecam-receiver` host application executable:
   ```bash
   codesign --force --deep --sign - --entitlements desktop/macos/PhoneCamReceiver.entitlements "desktop/build/macos/Release/phonecam-receiver"
   ```

3. Verify codesignature integrity and declared entitlements:
   ```bash
   codesign --verify --verbose "desktop/build/macos/Release/PhoneCamCMIO.systemextension"
   codesign -d --entitlements - "desktop/build/macos/Release/PhoneCamCMIO.systemextension"
   ```

### B. Production Distribution: Apple Developer ID Signing

For release distribution with a valid Apple Developer Account:

```bash
# Code sign with Hardened Runtime and Developer ID Application certificate
codesign --force --options runtime --sign "Developer ID Application: Your Team Name (TEAM_ID)" \
  --entitlements desktop/macos/PhoneCamCMIO.entitlements \
  "desktop/build/macos/Release/PhoneCamCMIO.systemextension"

codesign --force --options runtime --sign "Developer ID Application: Your Team Name (TEAM_ID)" \
  --entitlements desktop/macos/PhoneCamReceiver.entitlements \
  "desktop/build/macos/Release/phonecam-receiver"
```

---

## 3. macOS System Extension Approval Flow

Follow these steps to activate and approve the camera extension on macOS Ventura, Sonoma, or Sequoia:

### Step 1: Enable System Extensions Developer Mode
Allow unsigned or ad-hoc system extensions to register on your local Mac:

```bash
systemextensionsctl developer on
```

### Step 2: Copy Extension to System Directory
Copy the signed `.systemextension` bundle into `/Library/SystemExtensions/`:

```bash
sudo cp -R "desktop/build/macos/Release/PhoneCamCMIO.systemextension" /Library/SystemExtensions/
```

### Step 3: Install & Register System Extension
Trigger system extension registration:

```bash
systemextensionsctl install /Library/SystemExtensions/PhoneCamCMIO.systemextension
```

### Step 4: Authorize Extension in macOS System Settings
1. Open **System Settings -> Privacy & Security**.
2. Scroll down to **Security** or **Camera Extensions**.
3. Under *System Extension Blocked* or *Camera Extensions*, click **Allow** and enter your macOS administrator password.
4. If prompted to restart, approve the prompt.

### Step 5: Verify Registration & CoreMediaIO Device Status
List active system extensions:

```bash
systemextensionsctl list
```

Expected output:
```text
--- user extension state ---
com.phonecam.PhoneCamCMIO (1.0.0/1.0.0) [activated enabled]
```

List registered CoreMediaIO virtual cameras:

```bash
cmutil show
```

Expected device entry:
```text
Name: PhoneCam Virtual Camera
ID: A1B2C3D4-E5F6-7890-1234-56789ABCDEF0
Formats: 3840x2160 @ 60fps (32BGRA, 420v NV12), 1920x1080 @ 60fps
```

---

## 4. Host-Extension IPC Architecture & Frame Delivery

The `PhoneCamCMIO` extension operates as a sandboxed background daemon. Frame delivery from `phonecam-receiver` to the extension occurs via a zero-copy UNIX Domain Socket IPC protocol:

### IPC Protocol Specifications
- **Socket Path:** `/tmp/phonecam_cmio.sock`
- **Header Magic:** `0x5043414D` (`'PCAM'`)
- **Binary Header Structure (`PhoneCamIPCHeader`):**
  - `magic` (uint32_t): `0x5043414D`
  - `messageType` (uint32_t): `1` (Frame)
  - `width` (uint32_t): e.g. `3840`
  - `height` (uint32_t): e.g. `2160`
  - `pixelFormat` (uint32_t): `'BGRA'` (`0x42475241`) or `'420v'` (`0x34323076`)
  - `payloadSize` (uint32_t): Raw frame bytes size
  - `frameNumber` (uint64_t): Monotonic frame index
  - `timestampNs` (uint64_t): Host monotonic nanoseconds
  - `rtpTimestamp` (uint32_t): Source RTP timestamp
- **Fallback Generator:** When `phonecam-receiver` is idle or disconnected, `PhoneCamCMIO` automatically generates smooth 60 FPS fallback test pattern frames so camera applications remain live.

---

## 5. External macOS Consumer App Verification

Verify frame delivery from `PhoneCam Virtual Camera` across external macOS consumers:

### A. FaceTime
1. Launch **FaceTime.app**.
2. From the top menu bar, select **Video -> Camera -> PhoneCam Virtual Camera**.
3. Confirm live 4K60 video feed is visible.

### B. QuickTime Player
1. Launch **QuickTime Player.app**.
2. Select **File -> New Movie Recording**.
3. Click the drop-down arrow next to the red Record button.
4. Select **PhoneCam Virtual Camera** as the input camera source.
5. Verify smooth high-framerate preview.

### C. OBS Studio
1. Open **OBS Studio**.
2. Under **Sources**, click **+ -> Video Capture Device**.
3. Select **PhoneCam Virtual Camera** from the Device drop-down menu.
4. Set Resolution to **3840x2160** at **60 FPS**.

### D. Zoom / Google Meet / Teams
1. Open application Settings -> **Video**.
2. Change camera device to **PhoneCam Virtual Camera**.
3. Verify video stream initialization.

### E. CLI Verification via `ffmpeg` & `avfoundation`
List all macOS video input devices:

```bash
ffmpeg -f avfoundation -list_devices true -i ""
```

Ingest and measure frame rate from `PhoneCam Virtual Camera`:

```bash
ffmpeg -f avfoundation -framerate 60 -video_size 3840x2160 -i "PhoneCam Virtual Camera" -f null -
```

---

## 6. Uninstall or Reset CMIO Extension

To uninstall or reset the extension:

```bash
systemextensionsctl uninstall "-" com.phonecam.PhoneCamCMIO
sudo rm -rf /Library/SystemExtensions/PhoneCamCMIO.systemextension
```

---

## 7. Physical Hardware Test Procedure: 60-Second Samsung Galaxy Z Fold 5 4K60 Wi-Fi Stream

Follow these clear, numbered, copy-pasteable steps to physically execute a 60-second real continuous 4K60 HEVC video stream test using a Samsung Galaxy Z Fold 5 (SM-F946B / SM-F946U) over Wi-Fi.

### Step 1: Connect Phone & PC to the Same Wi-Fi Network
1. Connect your Samsung Galaxy Z Fold 5 and PC/Mac to the same 5 GHz or Wi-Fi 6 wireless network.
2. On your Samsung Z Fold 5, open **Settings -> About Phone -> Status Information -> IP Address** to obtain the phone's local IP address (e.g. `192.168.1.220`).

### Step 2: Build the Receiver Binary
Open terminal / command line and execute:
- **Windows:**
  ```powershell
  call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
  cmake -B build -S desktop -G "Ninja" -DCMAKE_MAKE_PROGRAM="C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe" -DFFMPEG_ROOT=C:/vcpkg/installed/x64-windows
  cmake --build build --config Release
  ```
- **macOS:**
  ```bash
  cmake -B desktop/build -S desktop -DPHONECAM_TARGET=macos
  cmake --build desktop/build --config Release
  ```

### Step 3: Launch PhoneCam App on Samsung Z Fold 5
1. Open the **PhoneCam** Android application on your Z Fold 5.
2. Select resolution **3840x2160 (4K)** at **60 FPS** with **HEVC (`c2.qcom.hevc.encoder`)**.
3. Tap **Start 4K60 UDP** to begin broadcasting RTP video on UDP port 5004.

### Step 4: Launch Receiver for 60-Second Verification
Launch `phonecam-receiver` with a 60-second timeout:
- **Windows:**
  ```powershell
  $env:PATH = "C:\vcpkg\installed\x64-windows\bin;" + $env:PATH
  .\build\windows\Release\phonecam-receiver.exe --connect <PHONE_IP> --width 3840 --height 2160 --fps 60 --duration 60 --diagnostic-dir ./zfold5_test_logs
  ```
- **macOS:**
  ```bash
  ./desktop/build/macos/Release/phonecam-receiver --connect <PHONE_IP> --width 3840 --height 2160 --fps 60 --duration 60
  ```

### Step 5: Verify Visuals and Console Metrics
During the 60-second test run, confirm:
1. **Visual Preview**: The preview window displays smooth 4K60 video without macroblock tearing, flickering, or frozen frames.
2. **Console Telemetry**:
   - `decoded_fps`: $\ge 58.0\text{ fps}$ (Target: 60.0 FPS)
   - `loss_pct`: $< 0.1\%$ post-NACK loss
   - `p50_latency`: $< 45.0\text{ ms}$
   - `p95_latency`: $< 70.0\text{ ms}$
   - Zero decoder errors.

---

## 8. Windows Virtual Camera Setup & External Consumer Verification Guide

This section details the exact, copy-pasteable steps to build, register, verify, and use the **PhoneCam Media Foundation Virtual Camera** and DirectShow softcam on Windows.

---

### 8.1 Prerequisites & System Requirements
- **Operating System:** Windows 11 (Build 22000 or newer recommended for native `IMFVirtualCamera` support) or Windows 10 (DirectShow Softcam).
- **Toolchain:** Visual Studio 2022 C++ Workload with MSVC `x64` toolset, CMake 3.24+.
- **Dependencies:** LGPL-clean FFmpeg runtime headers and dynamic libraries (`avcodec`, `avformat`, `avutil`, `swscale`).

---

### 8.2 Building the Windows Receiver & Virtual Camera DLLs

Open PowerShell (or Developer Command Prompt for VS 2022) and run:

```powershell
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
cmake -B build/windows -S desktop -G "Ninja" -DFFMPEG_ROOT="C:/vcpkg/installed/x64-windows"
cmake --build build/windows --config Release
```

The resulting binaries will be located at:
- Receiver executable: `build/windows/windows/Release/phonecam-receiver.exe`
- Media Foundation COM Source DLL: `build/windows/windows/Release/phonecam-mf-source.dll`
- Camera Verifier utility: `build/windows/windows/Release/phonecam-camera-verifier.exe`
- Source Compliance Test utility: `build/windows/windows/Release/test-source-compliance.exe`
- DirectShow Consumer Test utility: `build/windows/windows/Release/test-directshow-consumer.exe`

---

### 8.3 Registering the PhoneCam Virtual Camera on Windows

1. Open **PowerShell as Administrator**.
2. Run `phonecam-camera-verifier.exe` or `phonecam-receiver.exe` to register the Media Foundation virtual camera source:

```powershell
.\build\windows\windows\Release\phonecam-camera-verifier.exe
```

Registration automatically performs:
- Copying `phonecam-mf-source.dll` to public stable path `C:\ProgramData\PhoneCam\phonecam-mf-source.dll` (allowing Session 0 `FrameServer` access).
- Setting `icacls` permissions for `NT AUTHORITY\LOCAL SERVICE`.
- Registering CLSID `{1BF2F2F1-5C41-4C0B-B53B-B606627B60F3}` in HKLM registry under Media Foundation sources and COM.
- Registering the `IMFVirtualCamera` instance via `MFCreateVirtualCamera` API with friendly name `"PhoneCam Virtual Camera"`.

---

### 8.4 Verifying Frame Server Compliance & Virtual Camera Registration

Run the automated Frame Server compliance audit test suite:

```powershell
.\build\windows\windows\Release\test-source-compliance.exe
```

Expected Output:
```text
[Test Source Compliance] Starting Frame Server compliance audit on phonecam-mf-source.dll...
  [1/8] Verifying IUnknown... OK
  [2/8] Verifying IMFMediaEventGenerator... OK
  [3/8] Verifying IMFMediaSource... OK
  [4/8] Verifying IMFMediaSourceEx... OK
  [5/8] Verifying IMFGetService... OK
  [6/8] Verifying IKsControl... OK
  [7/8] Verifying Stream Descriptors & Mandatory Attributes... OK (Stream ID: 0, Category: PIN_CATEGORY_CAPTURE, Types: 0x1)
  [8/8] Verifying Pause() returning invalid-state result... OK (0xc00d3e82)
  [9/9] Testing IMFSourceReader sample reading directly from IMFMediaSource... OK (Read 30/30 samples successfully)

[COMPLIANCE PASS] All Media Foundation Virtual Camera Source compliance audits PASSED!
```

---

### 8.5 Format Negotiation & Stride Handling Specifications

The virtual camera pipeline supports both Media Foundation (`NV12`) and DirectShow (`BGR24` / `RGB32`):

| Media Subtype | Resolution | Frame Rate | Stride Calculation Formula | Buffer Alignment |
|---|---|---|---|---|
| `MFVideoFormat_NV12` | 1920x1080 / 3840x2160 | 30 / 60 FPS | `Stride = Width` (Y plane), `UV Stride = Width` | 16/64-byte row alignment (`width * height * 1.5`) |
| `MEDIASUBTYPE_RGB24` | 1920x1080 / 1280x720 | 30 / 60 FPS | `((Width * 24 + 31) / 32) * 4` | 4-byte scanline alignment |
| `MEDIASUBTYPE_RGB32` | 1920x1080 / 3840x2160 | 30 / 60 FPS | `Width * 4` | 4-byte scanline alignment |

Inter-Process Communication (IPC) transport uses Windows Shared Memory (`Local\PhoneCamVirtualCameraSharedMemory`), named mutex (`Local\PhoneCamVirtualCameraMutex`), and pulse event (`Local\PhoneCamVirtualCameraEvent`) for zero-copy frame buffer exchange between `phonecam-receiver.exe` and external consumer applications.

---

### 8.6 External Windows Consumer Application Verification

Verify `PhoneCam Virtual Camera` across standard Windows camera consumers:

#### A. OBS Studio (28.0+)
1. Open **OBS Studio**.
2. Click **+** under **Sources** -> **Video Capture Device**.
3. Select **PhoneCam Virtual Camera** from the Device drop-down menu.
4. Set Video Format to **NV12**, Resolution to **1920x1080** (or **3840x2160**), and FPS to **60**.
5. Verify smooth live video playback without tearing or color distortion.

#### B. Microsoft Teams / Zoom / Discord
1. Open Settings -> **Video / Audio & Video**.
2. Select **PhoneCam Virtual Camera** under Camera dropdown.
3. Confirm camera preview illuminates and displays active live stream.

#### C. WebRTC Browsers (Google Chrome / Microsoft Edge / Firefox)
1. Open browser camera test site (e.g. `webcamtests.com`).
2. Grant camera permissions.
3. Select **PhoneCam Virtual Camera**.
4. Confirm resolution, framerate (30/60 FPS), and NV12 pixel format detection.

#### D. FFmpeg DirectShow / Media Foundation CLI Capture
List all Windows DirectShow video capture devices:
```powershell
ffmpeg.exe -f dshow -list_devices true -i dummy
```

Capture frames directly from `PhoneCam Virtual Camera` via DirectShow:
```powershell
ffmpeg.exe -f dshow -i video="PhoneCam Virtual Camera" -vframes 60 -y dshow_test.mp4
```

---

### 8.7 Unregistering or Resetting the Windows Virtual Camera

To cleanly unregister and remove the virtual camera source:

```powershell
.\build\windows\windows\Release\phonecam-receiver.exe --unregister-vcam
```


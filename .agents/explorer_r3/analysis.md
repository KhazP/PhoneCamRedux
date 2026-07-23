# Round 3 P1 Audit & Research Specification: Softcam Consumer Test, USB Cable Fallback UX, and Beacon Discovery

**Date**: 2026-07-21  
**Agent**: explorer_r3  
**Target Repository**: `PhoneCamRedux`  
**Working Directory**: `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_r3`  

---

## Executive Summary

This document presents the complete audit findings, architectural analysis, and technical specifications for the three **Round 3 P1** backlog items:
1. **Windows DirectShow Softcam Automated Consumer Test (`test_directshow_consumer.cpp`)**
2. **USB Cable Fallback UX (Auto-Detection & Android Connection Status UI)**
3. **Beacon-based Auto-Discovery Protocol & Multi-Phone Pick-List**

All specifications provide concrete C++ and Kotlin code patterns, API definitions, data structures, and step-by-step verification methods designed for immediate implementation in subsequent rounds.

---

## 1. Windows DirectShow Softcam Automated C++ Consumer Test

### 1.1 Codebase & DirectShow Architecture Audit

#### Codebase Inspection Findings
- **Softcam Source**: Softcam integration is implemented in `desktop/windows/src/main.cpp` via `SoftcamSink`. It wraps `tshino/softcam` (C-API: `scCreateCamera`, `scSendFrame`, `scDeleteCamera`).
- **Branding & Identifiers**: Documented in `desktop/windows/SOFTCAM_BRANDING.md` and script `desktop/windows/scripts/Prepare-PhoneCamSoftcam.ps1`:
  - **Filter Name**: `"PhoneCam Virtual Camera"`
  - **Stream Name**: `"PhoneCam Virtual Camera Stream"`
  - **CLSID**: `{1BF2F2F1-5C41-4C0B-B53B-B606627B60F3}`
  - **Category**: `CLSID_VideoInputDeviceCategory` (`{8648082B-410E-11CE-4EE0-00AA0057B28B}`)
- **Format Negotiation**: Upstream `softcam` registers a DirectShow source filter (`CSource` / `CSourceStream`) providing `VIDEOINFOHEADER` formats:
  - Default pixel formats: `MEDIASUBTYPE_RGB24`, `MEDIASUBTYPE_RGB32`, `MEDIASUBTYPE_ARGB32`, `MEDIASUBTYPE_NV12`, `MEDIASUBTYPE_YUY2`.
  - Resolution: Dynamic, matching `scCreateCamera(width, height, fps)`.

#### DirectShow Consumer Architecture
A DirectShow video consumer (such as OBS Studio, Zoom, Teams, or a custom test harness) acts as a **Filter Graph**. To pull frames programmatically:
1. **System Device Enumerator** (`ICreateDevEnum`) enumerates monikers in `CLSID_VideoInputDeviceCategory`.
2. **Source Filter Creation**: The moniker for `"PhoneCam Virtual Camera"` is bound to an `IBaseFilter`.
3. **Sample Grabber Filter**: `CLSID_SampleGrabber` is instantiated to intercept uncompressed frames.
4. **Null Renderer Filter**: `CLSID_NullRenderer` (`{C1F400A1-3F08-11D3-9F0B-006008039E37}`) acts as the graph sink to discard samples after grabber processing.
5. **Graph Builder**: `ICaptureGraphBuilder2` or `IGraphBuilder` connects:
   `[PhoneCam Source Filter] -> [Sample Grabber Filter] -> [Null Renderer]`
6. **Media Control**: `IMediaControl::Run()` starts frame flow; `ISampleGrabberCB::BufferCB` receives raw frame buffers.

---

### 1.2 Specification for `test_directshow_consumer.cpp`

The automated test binary `test_directshow_consumer.cpp` will reside under `desktop/windows/tests/` or `desktop/tests/` and verify that the virtual camera driver exposes a compliant DirectShow interface.

#### 1.2.1 Core Test Components & COM Setup

```cpp
// DirectShow & COM Headers
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dshow.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

// Explicit Sample Grabber & DirectShow GUIDs (prevents dependency on deprecated qedit.h)
static const GUID CLSID_SampleGrabber = 
    { 0xC1F400A0, 0x3F08, 0x11D3, { 0x9F, 0x08, 0x00, 0x60, 0x08, 0x03, 0x9E, 0x37 } };
static const GUID IID_ISampleGrabber = 
    { 0x6B652FFF, 0x111D, 0x414E, { 0xA9, 0x8A, 0x4C, 0xFB, 0xD9, 0x70, 0xD1, 0x80 } };
static const GUID CLSID_NullRenderer = 
    { 0xC1F400A1, 0x3F08, 0x11D3, { 0x9F, 0x08, 0x00, 0x60, 0x08, 0x03, 0x9E, 0x37 } };

// DirectShow ISampleGrabber Interface definition
struct ISampleGrabberCB : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SampleCB(double SampleTime, IMediaSample *pSample) = 0;
    virtual HRESULT STDMETHODCALLTYPE BufferCB(double SampleTime, BYTE *pBuffer, long BufferLen) = 0;
};

struct ISampleGrabber : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetOneShot(BOOL OneShot) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetMediaType(const AM_MEDIA_TYPE *pType) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetConnectedMediaType(AM_MEDIA_TYPE *pType) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetBufferSamples(BOOL BufferThem) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentBuffer(long *pBufferSize, long *pBuffer) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentSample(IMediaSample **ppSample) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCallback(ISampleGrabberCB *pCallback, long WhichMethodToCallback) = 0;
};
```

#### 1.2.2 Sample Callback & Stride/Dimension Validation Logic

```cpp
class FrameValidatorCB : public ISampleGrabberCB {
public:
    int expectedWidth = 1280;
    int expectedHeight = 720;
    GUID expectedSubtype = MEDIASUBTYPE_RGB24;

    std::atomic<int> frameCount{0};
    std::atomic<bool> strideValid{true};
    std::atomic<bool> dimensionsValid{true};
    std::atomic<bool> dataValid{true};
    std::string errorMessage;

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override {
        if (riid == IID_IUnknown || riid == __uuidof(ISampleGrabberCB)) {
            *ppv = static_cast<ISampleGrabberCB*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 1; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }

    STDMETHODIMP SampleCB(double, IMediaSample*) override { return S_OK; }

    STDMETHODIMP BufferCB(double sampleTime, BYTE *pBuffer, long bufferLen) override {
        if (!pBuffer || bufferLen <= 0) return E_POINTER;

        // Calculate expected pitch (stride) for RGB24 / RGB32 / NV12
        size_t expectedBpp = 3;
        if (expectedSubtype == MEDIASUBTYPE_RGB32 || expectedSubtype == MEDIASUBTYPE_ARGB32) {
            expectedBpp = 4;
        }

        // Stride in DirectShow RGB formats is 4-byte aligned per row
        size_t calculatedStride = ((expectedWidth * expectedBpp * 8 + 31) / 32) * 4;
        size_t expectedMinSize = calculatedStride * expectedHeight;

        if (expectedSubtype == MEDIASUBTYPE_NV12) {
            // NV12 format size: Y plane (W * H) + UV plane (W * H / 2)
            expectedMinSize = expectedWidth * expectedHeight * 3 / 2;
        }

        if (static_cast<size_t>(bufferLen) < expectedMinSize) {
            strideValid = false;
            errorMessage = "Buffer length (" + std::to_string(bufferLen) + 
                           ") smaller than expected minimum (" + std::to_string(expectedMinSize) + ")";
            return S_OK;
        }

        // Validate content is non-zero (active video frames)
        bool hasNonZeroBytes = false;
        const uint8_t* ptr = pBuffer;
        for (long i = 0; i < std::min(bufferLen, 4096L); ++i) {
            if (ptr[i] != 0) {
                hasNonZeroBytes = true;
                break;
            }
        }
        if (!hasNonZeroBytes) {
            dataValid = false;
        }

        frameCount++;
        return S_OK;
    }
};
```

#### 1.2.3 Device Enumeration & Graph Pipeline Execution

```cpp
int main(int argc, char** argv) {
    std::string targetDeviceName = "PhoneCam Virtual Camera";
    int reqWidth = 1280;
    int reqHeight = 720;
    int reqSeconds = 3;

    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(hr)) return 1;

    // 1. Enumerate Video Input Devices
    ICreateDevEnum* pDevEnum = nullptr;
    hr = CoCreateInstance(CLSID_SystemDeviceEnum, NULL, CLSCTX_INPROC_SERVER,
                          IID_ICreateDevEnum, (void**)&pDevEnum);
    if (FAILED(hr)) {
        std::cerr << "Failed to create System Device Enumerator\n";
        CoUninitialize();
        return 1;
    }

    IEnumMoniker* pEnum = nullptr;
    hr = pDevEnum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &pEnum, 0);
    if (hr != S_OK) {
        std::cout << "No video capture devices found in system (Softcam not registered). Skipping test.\n";
        pDevEnum->Release();
        CoUninitialize();
        return 77; // Standard CTest SKIP exit code
    }

    IMoniker* pTargetMoniker = nullptr;
    IMoniker* pMoniker = nullptr;
    while (pEnum->Next(1, &pMoniker, NULL) == S_OK) {
        IPropertyBag* pPropBag = nullptr;
        hr = pMoniker->BindToStorage(0, 0, IID_IPropertyBag, (void**)&pPropBag);
        if (SUCCEEDED(hr)) {
            VARIANT var;
            VariantInit(&var);
            hr = pPropBag->Read(L"FriendlyName", &var, 0);
            if (SUCCEEDED(hr)) {
                std::wstring wname(var.bstrVal);
                std::string name(wname.begin(), wname.end());
                if (name.find(targetDeviceName) != std::string::npos) {
                    pTargetMoniker = pMoniker;
                    pTargetMoniker->AddRef();
                    VariantClear(&var);
                    pPropBag->Release();
                    pMoniker->Release();
                    break;
                }
                VariantClear(&var);
            }
            pPropBag->Release();
        }
        pMoniker->Release();
    }
    pEnum->Release();
    pDevEnum->Release();

    if (!pTargetMoniker) {
        std::cerr << "Target camera '" << targetDeviceName << "' not found.\n";
        CoUninitialize();
        return 77; // SKIP
    }

    // 2. Build DirectShow Graph
    IGraphBuilder* pGraph = nullptr;
    CoCreateInstance(CLSID_FilterGraph, NULL, CLSCTX_INPROC_SERVER, IID_IGraphBuilder, (void**)&pGraph);

    IBaseFilter* pSourceFilter = nullptr;
    pTargetMoniker->BindToObject(NULL, NULL, IID_IBaseFilter, (void**)&pSourceFilter);
    pGraph->AddFilter(pSourceFilter, L"PhoneCam Source");

    IBaseFilter* pGrabberFilter = nullptr;
    CoCreateInstance(CLSID_SampleGrabber, NULL, CLSCTX_INPROC_SERVER, IID_IBaseFilter, (void**)&pGrabberFilter);
    pGraph->AddFilter(pGrabberFilter, L"SampleGrabber");

    ISampleGrabber* pGrabber = nullptr;
    pGrabberFilter->QueryInterface(IID_ISampleGrabber, (void**)&pGrabber);

    // 3. Negotiate MediaType (RGB24 / RGB32 / NV12)
    AM_MEDIA_TYPE mt{};
    mt.majortype = MEDIATYPE_Video;
    mt.subtype = MEDIASUBTYPE_RGB24; // Test RGB24 negotiation
    pGrabber->SetMediaType(&mt);
    pGrabber->SetBufferSamples(TRUE);

    FrameValidatorCB validator;
    validator.expectedWidth = reqWidth;
    validator.expectedHeight = reqHeight;
    validator.expectedSubtype = MEDIASUBTYPE_RGB24;
    pGrabber->SetCallback(&validator, 1); // 1 = BufferCB

    IBaseFilter* pNullRenderer = nullptr;
    CoCreateInstance(CLSID_NullRenderer, NULL, CLSCTX_INPROC_SERVER, IID_IBaseFilter, (void**)&pNullRenderer);
    pGraph->AddFilter(pNullRenderer, L"NullRenderer");

    // 4. Connect Pins
    ICaptureGraphBuilder2* pBuilder = nullptr;
    CoCreateInstance(CLSID_CaptureGraphBuilder2, NULL, CLSCTX_INPROC_SERVER, IID_ICaptureGraphBuilder2, (void**)&pBuilder);
    pBuilder->SetFiltergraph(pGraph);

    hr = pBuilder->RenderStream(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, pSourceFilter, pGrabberFilter, pNullRenderer);
    if (FAILED(hr)) {
        std::cerr << "Failed to render stream / negotiate MediaType: 0x" << std::hex << hr << "\n";
        // Clean up & return failure
        return 2;
    }

    // Verify Connected MediaType
    AM_MEDIA_TYPE connMt{};
    pGrabber->GetConnectedMediaType(&connMt);
    if (connMt.formattype == FORMAT_VideoInfo && connMt.cbFormat >= sizeof(VIDEOINFOHEADER)) {
        VIDEOINFOHEADER* vih = (VIDEOINFOHEADER*)connMt.pbFormat;
        std::cout << "Connected MediaType: " << vih->bmiHeader.biWidth << "x" << std::abs(vih->bmiHeader.biHeight)
                  << " bpp=" << vih->bmiHeader.biBitCount << "\n";
    }

    // 5. Run Graph & Collect Frames
    IMediaControl* pControl = nullptr;
    pGraph->QueryInterface(IID_IMediaControl, (void**)&pControl);
    pControl->Run();

    std::this_thread::sleep_for(std::chrono::seconds(reqSeconds));

    pControl->Stop();

    // 6. Validation Assertions
    std::cout << "Consumer test collected " << validator.frameCount.load() << " frames in " << reqSeconds << "s.\n";

    bool pass = validator.frameCount.load() >= (reqSeconds * 15) &&
                validator.strideValid.load() &&
                validator.dimensionsValid.load() &&
                validator.dataValid.load();

    if (!pass) {
        std::cerr << "DirectShow Consumer Test FAILED! " << validator.errorMessage << "\n";
    } else {
        std::cout << "DirectShow Consumer Test PASSED successfully.\n";
    }

    // Cleanup COM
    pControl->Release();
    pBuilder->Release();
    pNullRenderer->Release();
    pGrabber->Release();
    pGrabberFilter->Release();
    pSourceFilter->Release();
    pTargetMoniker->Release();
    pGraph->Release();
    CoUninitialize();

    return pass ? 0 : 2;
}
```

---

## 2. USB Cable Fallback UX (Auto-Detection & Android Connection Status UI)

### 2.1 Codebase Audit of USB Streaming Path

1. **Windows Receiver Architecture**:
   - Receiver CLI accepts `--connect <host>` (UDP mode default) or `--tcp` flag.
   - `phonecam::PhoneCamClient` in `desktop/core/phonecam_client.h` supports `TransportMode::TCP` and `TransportMode::UDP`.
   - Control protocol operates on port **47822** (`CONTROL_PORT`).
   - When USB cable is plugged in, user runs `adb forward tcp:47822 tcp:47822`. Local connections to `127.0.0.1:47822` route directly to Android device over USB ADB wire.

2. **Android Sender Architecture**:
   - `Stream4kController.kt` binds a `ServerSocket` on `CONTROL_PORT` (47822) inside `tcpControlLoop()`.
   - When a TCP client connects, `Stream4kController` launches `TcpStreamSender` (framing HEVC RTP packets with channel byte headers).
   - Currently, Android UI in `RtspMainActivity.kt` displays a generic RTSP URL `rtsp://<ip>:8554/` without indicating whether the connection is active via ADB/USB or Wi-Fi.

---

### 2.2 Desktop Auto-Detection Specification (`desktop/windows/src/main.cpp`)

The desktop receiver will attempt USB auto-detection prior to performing Wi-Fi discovery:

#### Auto-Detection Sequence
```
[Start phonecam-receiver]
        │
        ▼
Probe 127.0.0.1:47822 (TCP socket, timeout 200ms)
        │
   ┌────┴──────────────────────────┐
   │ Connected                     │ Failed / Refused
   ▼                               ▼
Send "PHONECAM4K ping"      Run UDP Beacon Discovery
   │                        or Wi-Fi Connect
   ├───────────────────────────────┐
   │ Valid pong received           │ Invalid / Timeout
   ▼                               ▼
Switch to TCP Mode:          Use UDP Mode
- target = "127.0.0.1"
- transport = TCP
- UI: "Connected via USB (adb forward)"
```

#### C++ Auto-Detection Implementation Snippet
```cpp
bool autoDetectAdbUsbTunnel(std::string& outHost, bool& outTcp) {
    SocketRuntime runtime;
    SocketHandle sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == kInvalidSocket) return false;

    // Set non-blocking or short timeout (200ms)
#if defined(_WIN32)
    DWORD timeout = 200;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout, sizeof(timeout));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeout, sizeof(timeout));
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(47822);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (connect(sock, (sockaddr*)&addr, sizeof(addr)) < 0) {
        closeSocket(sock);
        return false;
    }

    // Send PHONECAM4K ping over TCP channel 1
    // Header: Channel 1 (1 byte), Reserved 0 (1 byte), Length (4 bytes)
    std::string pingCmd = "{\"version\":\"1.0\",\"type\":\"ping\"}";
    uint32_t len = htonl(static_cast<uint32_t>(pingCmd.size()));
    
    std::vector<uint8_t> frame(6 + pingCmd.size());
    frame[0] = 1; // Channel 1 = Control
    frame[1] = 0;
    std::memcpy(&frame[2], &len, 4);
    std::memcpy(&frame[6], pingCmd.data(), pingCmd.size());

    if (send(sock, (const char*)frame.data(), static_cast<int>(frame.size()), 0) <= 0) {
        closeSocket(sock);
        return false;
    }

    // Read reply header + body
    char headerBuf[6];
    if (recv(sock, headerBuf, 6, 0) == 6) {
        uint32_t replyLen = ntohl(*reinterpret_cast<uint32_t*>(&headerBuf[2]));
        if (replyLen > 0 && replyLen < 4096) {
            std::vector<char> replyBuf(replyLen + 1, 0);
            if (recv(sock, replyBuf.data(), replyLen, 0) == static_cast<int>(replyLen)) {
                std::string replyStr(replyBuf.data());
                if (replyStr.find("pong") != std::string::npos) {
                    closeSocket(sock);
                    outHost = "127.0.0.1";
                    outTcp = true;
                    std::cout << "[USB UX] Auto-detected ADB forward TCP tunnel at 127.0.0.1:47822! Auto-switching to USB mode.\n";
                    return true;
                }
            }
        }
    }

    closeSocket(sock);
    return false;
}
```

---

### 2.3 Android Connection Status UI Specification (`RtspMainActivity.kt`)

#### 2.3.1 Connection Mode Detector Logic

Android detects connection mode by evaluating two orthogonal signals:
1. **Active Protocol Transport**: Inspect `client.inetAddress.isLoopbackAddress` in `Stream4kController.kt`.
2. **USB Hardware Intent Receiver**: Monitor system USB broadcast intents.

```kotlin
package com.phonecam

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.hardware.usb.UsbManager
import android.os.Build

enum class ConnectionTransportType {
    DISCONNECTED,
    WIFI_UDP,
    WIFI_RTSP,
    USB_ADB_FORWARD
}

class UsbConnectionMonitor(
    private val context: Context,
    private val onStatusChanged: (isUsbConnected: Boolean, isAdbActive: Boolean) -> Unit
) {
    private var receiver: BroadcastReceiver? = null

    fun start() {
        receiver = object : BroadcastReceiver() {
            override fun onReceive(ctx: Context?, intent: Intent?) {
                if (intent?.action == "android.hardware.usb.action.USB_STATE") {
                    val connected = intent.getBooleanExtra(UsbManager.USB_CONNECTED, false)
                    val adb = intent.getBooleanExtra(UsbManager.USB_FUNCTION_ADB, false)
                    onStatusChanged(connected, adb)
                }
            }
        }
        val filter = IntentFilter("android.hardware.usb.action.USB_STATE")
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            context.registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED)
        } else {
            context.registerReceiver(receiver, filter)
        }
    }

    fun stop() {
        receiver?.let { context.unregisterReceiver(it) }
        receiver = null
    }
}
```

#### 2.3.2 Layout & UI Indicator in `RtspMainActivity.kt`

In `activity_rtsp.xml` and `RtspMainActivity.kt`, add a high-visibility connection badge:

```xml
<!-- USB / WiFi Connection Badge Component -->
<LinearLayout
    android:id="@+id/connectionStatusBadge"
    android:layout_width="wrap_content"
    android:layout_height="wrap_content"
    android:orientation="horizontal"
    android:padding="8dp"
    android:background="@drawable/badge_background_usb"
    android:gravity="center_vertical">

    <ImageView
        android:id="@+id/connectionStatusIcon"
        android:layout_width="20dp"
        android:layout_height="20dp"
        android:src="@drawable/ic_usb_cable"
        app:tint="#FFFFFF" />

    <TextView
        android:id="@+id/connectionStatusText"
        android:layout_width="wrap_content"
        android:layout_height="wrap_content"
        android:layout_marginStart="6dp"
        android:textColor="#FFFFFF"
        android:textStyle="bold"
        android:textSize="14sp"
        android:text="USB (adb forward tcp:47822)" />
</LinearLayout>
```

#### Kotlin Controller Integration
```kotlin
fun updateConnectionBadge(transportType: ConnectionTransportType, bitrateMbps: Double?) {
    runOnUiThread {
        when (transportType) {
            ConnectionTransportType.USB_ADB_FORWARD -> {
                connectionStatusBadge.setBackgroundResource(R.drawable.badge_bg_green)
                connectionStatusIcon.setImageResource(R.drawable.ic_usb_cable)
                val mbpsStr = bitrateMbps?.let { String.format(Locale.US, " | %.1f Mbps", it) } ?: ""
                connectionStatusText.text = "USB (adb forward)$mbpsStr"
            }
            ConnectionTransportType.WIFI_UDP -> {
                connectionStatusBadge.setBackgroundResource(R.drawable.badge_bg_blue)
                connectionStatusIcon.setImageResource(R.drawable.ic_wifi)
                val mbpsStr = bitrateMbps?.let { String.format(Locale.US, " | %.1f Mbps", it) } ?: ""
                connectionStatusText.text = "WiFi (UDP 4K60)$mbpsStr"
            }
            ConnectionTransportType.WIFI_RTSP -> {
                connectionStatusBadge.setBackgroundResource(R.drawable.badge_bg_blue)
                connectionStatusIcon.setImageResource(R.drawable.ic_wifi)
                connectionStatusText.text = "WiFi (RTSP Legacy)"
            }
            ConnectionTransportType.DISCONNECTED -> {
                connectionStatusBadge.setBackgroundResource(R.drawable.badge_bg_gray)
                connectionStatusIcon.setImageResource(R.drawable.ic_disconnected)
                connectionStatusText.text = "Waiting for connection (USB / WiFi)"
            }
        }
    }
}
```

---

## 3. Beacon-based Auto-Discovery & Pairing Protocol

### 3.1 UDP Beacon Protocol Specification

#### Protocol Overview
- **Multicast / Broadcast Port**: `47823` (UDP)
- **Multicast Group**: `239.255.47.82` (or IPv4 Broadcast `255.255.255.255` fallback)
- **Interval**: 1.0 second
- **Encoding**: UTF-8 JSON

#### Beacon Payload Schema
```json
{
  "magic": "PHONECAM_BEACON",
  "version": 2,
  "device_id": "android-a1b2c3d4e5f6",
  "device_name": "Google Pixel 8 Pro",
  "platform": "android",
  "ip": "192.168.1.50",
  "control_port": 47822,
  "media_port": 5004,
  "rtsp_url": "rtsp://192.168.1.50:8554/",
  "pair_code": "123456",
  "state": "idle",
  "active_resolution": {
    "width": 3840,
    "height": 2160,
    "fps": 60
  },
  "supported_profiles": [
    {"width": 3840, "height": 2160, "fps": 60, "bitrate": 35000000},
    {"width": 1920, "height": 1080, "fps": 60, "bitrate": 12000000}
  ],
  "timestamp_ms": 1784570349000
}
```

---

### 3.2 Desktop C++ Core Implementation (`phonecam_beacon.h` / `phonecam_beacon.cpp`)

#### Header Specification (`phonecam_beacon.h`)
```cpp
#pragma once
#include <string>
#include <vector>
#include <map>
#include <chrono>
#include <mutex>
#include <memory>
#include <thread>
#include <atomic>

namespace phonecam {

constexpr int kBeaconPort = 47823;
constexpr const char* kBeaconMulticastGroup = "239.255.47.82";

struct DiscoveredPhoneDevice {
    std::string deviceId;
    std::string deviceName;
    std::string platform; // "android" or "ios"
    std::string ip;
    int controlPort = 47822;
    int mediaPort = 5004;
    std::string rtspUrl;
    std::string pairCode;
    std::string state; // "idle", "streaming", "paired"
    int width = 3840;
    int height = 2160;
    int fps = 60;
    std::chrono::steady_clock::time_point lastSeen;
};

class BeaconListener {
public:
    BeaconListener();
    ~BeaconListener();

    bool start(int listenPort = kBeaconPort);
    void stop();

    // Retrieves list of active devices, purging any not seen for > 3.0s
    std::vector<DiscoveredPhoneDevice> getActiveDevices(const std::string& requiredPairCode = "");

private:
    void listenLoop();

    std::atomic<bool> running_{false};
    int listenPort_ = kBeaconPort;
    std::thread listenThread_;
    std::mutex devicesMutex_;
    std::map<std::string, DiscoveredPhoneDevice> devicesById_;
};

} // namespace phonecam
```

#### Implementation Highlights (`phonecam_beacon.cpp`)
```cpp
#include "phonecam_beacon.h"
#include <iostream>
#include <sstream>
#include <cstring>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#endif

namespace phonecam {

BeaconListener::BeaconListener() {}

BeaconListener::~BeaconListener() {
    stop();
}

bool BeaconListener::start(int listenPort) {
    if (running_) return true;
    listenPort_ = listenPort;
    running_ = true;
    listenThread_ = std::thread(&BeaconListener::listenLoop, this);
    return true;
}

void BeaconListener::stop() {
    running_ = false;
    if (listenThread_.joinable()) {
        listenThread_.join();
    }
}

void BeaconListener::listenLoop() {
    // 1. Create UDP socket & bind SO_REUSEADDR
    // 2. Join Multicast Group 239.255.47.82 (ip_mreq mreq)
    // 3. Loop recvfrom() with select/timeout
    // 4. Parse JSON payload (magic == "PHONECAM_BEACON")
    // 5. Update devicesById_[deviceId] under lock
}

std::vector<DiscoveredPhoneDevice> BeaconListener::getActiveDevices(const std::string& requiredPairCode) {
    std::lock_guard<std::mutex> lock(devicesMutex_);
    auto now = std::chrono::steady_clock::now();
    std::vector<DiscoveredPhoneDevice> active;

    for (auto it = devicesById_.begin(); it != devicesById_.end(); ) {
        double elapsedSec = std::chrono::duration<double>(now - it->second.lastSeen).count();
        if (elapsedSec > 3.0) {
            it = devicesById_.erase(it); // Expire stale device
        } else {
            if (requiredPairCode.empty() || it->second.pairCode == requiredPairCode) {
                active.push_back(it->second);
            }
            ++it;
        }
    }
    return active;
}

} // namespace phonecam
```

---

### 3.3 Android Sender Implementation (`PhoneCamBeaconBroadcaster.kt`)

```kotlin
package com.phonecam

import android.os.Build
import android.util.Log
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.nio.charset.StandardCharsets

class PhoneCamBeaconBroadcaster(
    private val deviceId: String,
    private val getPairingCode: () -> String,
    private val getStreamProfile: () -> StreamProfile,
    private val getIsStreaming: () -> Boolean
) {
    @Volatile private var running = false
    private var broadcasterThread: Thread? = null

    fun start() {
        if (running) return
        running = true
        broadcasterThread = Thread({ broadcastLoop() }, "PhoneCamBeaconBroadcaster").apply {
            isDaemon = true
            start()
        }
    }

    fun stop() {
        running = false
        broadcasterThread?.interrupt()
        broadcasterThread = null
    }

    private fun broadcastLoop() {
        try {
            DatagramSocket().use { socket ->
                socket.broadcast = true
                val groupAddr = InetAddress.getByName("239.255.47.82")
                val globalBroadcast = InetAddress.getByName("255.255.255.255")

                while (running) {
                    val profile = getStreamProfile()
                    val pairCode = getPairingCode()
                    val state = if (getIsStreaming()) "streaming" else "idle"

                    val jsonPayload = """
                    {
                      "magic": "PHONECAM_BEACON",
                      "version": 2,
                      "device_id": "$deviceId",
                      "device_name": "${Build.MANUFACTURER} ${Build.MODEL}",
                      "platform": "android",
                      "pair_code": "$pairCode",
                      "state": "$state",
                      "active_resolution": {
                        "width": ${profile.width},
                        "height": ${profile.height},
                        "fps": ${profile.fps}
                      },
                      "timestamp_ms": ${System.currentTimeMillis()}
                    }
                    """.trimIndent()

                    val bytes = jsonPayload.toByteArray(StandardCharsets.UTF_8)
                    
                    // Send to multicast group
                    val packetMcast = DatagramPacket(bytes, bytes.size, groupAddr, 47823)
                    socket.send(packetMcast)

                    // Send to IPv4 broadcast
                    val packetBcast = DatagramPacket(bytes, bytes.size, globalBroadcast, 47823)
                    socket.send(packetBcast)

                    Thread.sleep(1000)
                }
            }
        } catch (e: Exception) {
            Log.w("PhoneCamBeacon", "Beacon thread exit: ${e.message}")
        }
    }
}
```

---

### 3.4 Receiver Multi-Phone Pick-List Specification

When multiple PhoneCam senders emit beacons on the local network, the receiver (`phonecam-receiver`) presents an interactive or programmatic selection.

#### CLI Usage & Pick-List Logic
```
Usage:
  phonecam-receiver --discover [--pair-code 123456] [--select-device <index_or_name>] [--auto-select-first]
```

#### Pick-List Console UI Specification
```
[PhoneCam Beacon Discovery] Listening on UDP 47823 for 3 seconds...

Discovered 3 PhoneCam Sender(s):
 --------------------------------------------------------------------------------------
 # | Device Name        | IP Address   | Platform | State     | Resolution | Pair Code
 --------------------------------------------------------------------------------------
 1 | Google Pixel 8 Pro | 192.168.1.50 | Android  | IDLE      | 4K @ 60fps | 123456
 2 | Samsung Galaxy S23 | 192.168.1.52 | Android  | STREAMING | 4K @ 60fps | 654321
 3 | iPhone 15 Pro      | 192.168.1.55 | iOS      | IDLE      | 1080p@60fps| 123456
 --------------------------------------------------------------------------------------

Select device number [1-3] or press Enter for default [1]: 
```

#### Programmatic Selection Logic (`main.cpp`)
```cpp
phonecam::DiscoveredPhoneDevice selectDevice(
    const std::vector<phonecam::DiscoveredPhoneDevice>& devices,
    const std::string& requestedNameOrIp,
    bool autoSelectFirst
) {
    if (devices.empty()) throw std::runtime_error("No devices found.");
    if (devices.size() == 1 || autoSelectFirst) return devices.front();

    if (!requestedNameOrIp.empty()) {
        for (const auto& dev : devices) {
            if (dev.deviceName.find(requestedNameOrIp) != std::string::npos || dev.ip == requestedNameOrIp) {
                return dev;
            }
        }
        std::cerr << "Requested device '" << requestedNameOrIp << "' not found. Falling back to pick-list.\n";
    }

    // Interactive Prompt
    std::cout << "Select device [1-" << devices.size() << "] (default 1): ";
    std::string input;
    std::getline(std::cin, input);
    int choice = 1;
    try {
        if (!input.empty()) choice = std::stoi(input);
    } catch (...) { choice = 1; }

    choice = std::clamp(choice, 1, static_cast<int>(devices.size()));
    return devices[choice - 1];
}
```

---

## 4. Synthesis & Verification Protocol

### Verification Steps for Subsequent Implementations

1. **DirectShow Softcam Consumer Test Verification**:
   - Build test: `cmake --build build/windows-receiver --target test_directshow_consumer --config Release`
   - Execution: Run `./test_directshow_consumer.exe` with softcam registered.
   - Assert: Check return code `0`, verify stdout reports `Connected MediaType: 1280x720 bpp=24`, and `>= 45` valid frames pulled over 3 seconds.

2. **USB Cable Fallback UX Verification**:
   - Desktop auto-switch: Run `adb forward tcp:47822 tcp:47822`. Launch `phonecam-receiver.exe` without IP flags. Verify stdout prints `[USB UX] Auto-detected ADB forward TCP tunnel at 127.0.0.1:47822!`.
   - Android UI: Plug in USB cable with ADB active. Start stream. Verify status badge displays `USB (adb forward)`. Unplug cable; verify UI transitions to `WiFi (UDP)`.

3. **Beacon-based Auto-Discovery Verification**:
   - Multi-device discovery: Launch synthetic beacon senders on ports 47823 (e.g. 2 instances).
   - Run `phonecam-receiver.exe --discover`. Verify both devices are parsed, displayed in pick-list, and selection succeeds.

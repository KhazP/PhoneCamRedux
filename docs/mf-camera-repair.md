# PhoneCamRedux Windows 11 Media Foundation Virtual Camera Repair & Architecture

## Executive Summary

This document details the exact audit findings, root cause analysis, IPC protocol specification, and architectural design for fixing the integration between PhoneCamRedux's high-performance Android-to-Windows video receiver pipeline and the Windows 11 Media Foundation virtual camera (`phonecam-mf-source.dll`).

---

## 1. Baseline Audit & Root Cause Analysis

Before our repairs, empirical analysis of the codebase revealed that while the Android-to-Windows transport and HEVC D3D11VA GPU decoding pipeline were fully operational, the Media Foundation Virtual Camera was completely disconnected from the receiver.

### Summary of Identified Issues

| # | Component | Original Behavior | Required Correct Behavior |
|---|---|---|---|
| 1 | Receiver (`main.cpp`) | `MfVirtualCameraSink` was initialized with a `nullptr` staging texture. Its GPU frame readback branch failed silently. | Receiver creates and manages its own D3D11 staging texture for stride-aware GPU-to-CPU readback. |
| 2 | MF Source DLL (`mf_source_dll.cpp`) | `PhoneCamVirtualMediaStream::workerThread()` generated a synthetic gray 1920×1080 30fps NV12 pattern with `memset()` and completely ignored receiver IPC. | `workerThread()` consumes real frames from `VirtualCameraIpcReader` and streams them via `IMFSample` objects. |
| 3 | IPC Reader (`virtual_camera_ipc.h`) | `VirtualCameraIpcReader` was defined in `virtual_camera_ipc.h` but was never included or instantiated inside `mf_source_dll.cpp`. | `VirtualCameraIpcReader` is integrated directly into `PhoneCamVirtualMediaStream`. |
| 4 | IPC Protocol & Header | Contained only an `isNv12` boolean. Used a single globally locked shared memory frame buffer with `getNullDaclSecurityAttributes()`. | Versioned protocol header with explicit format enum (`BGRA32`, `NV12`, `YUY2`), rational FPS, plane strides/offsets, 3-slot ring buffer, and explicit ACLs for Local Service access. |
| 5 | Pixel Format Alignment | Receiver output BGRA32 frames while MF Source advertised fixed NV12. Formats and strides mismatched. | Pixel format, dimensions, plane layout, and strides are explicitly specified in IPC header and matched in MF media types. |
| 6 | Media Types Advertised | Source advertised only fixed 1920×1080 NV12 at 30 fps. | Expose 4K30, 1080p60, 1080p30, 720p30 (NV12 / YUY2 / RGB32) and perform proper scaling/cropping when consumer requests non-native modes. |
| 7 | COM & Registration | `AddDeviceSourceInfo()` was called with custom media-source CLSID string. Event queues were shared/confused. | Remove erroneous `AddDeviceSourceInfo()` call. Separate source and stream event queues cleanly. |

---

## 2. Updated Architecture & Frame Flow

```
Android Camera2 (HEVC Hardware Encode)
       │
       ▼ (RTP / UDP / USB Transport)
Windows Receiver (`phonecam-receiver.exe`)
       │
       ▼ (D3D11VA Hardware Decode -> NV12 Texture)
  ┌────┴─────────────────────────┐
  │                              │
  ▼                              ▼
Branch A: Preview            Branch B: Virtual Camera Processing
NV12 -> BGRA (Swap Chain)    D3D11 Video Processor (Scale / Rotate / NV12)
                                 │
                                 ▼
                             NV12 Staging Texture (GPU Readback)
                                 │
                                 ▼ (Stride-Aware Copy)
                             3-Slot IPC Ring Buffer (`Global\PhoneCam.VirtualCamera...`)
                                 │
                                 ▼
Windows 11 Frame Server (`phonecam-mf-source.dll`)
       │
       ▼ (`VirtualCameraIpcReader` -> `MFCreate2DMediaBuffer` / `IMFSample`)
Webcam Consumers (Windows Camera, Chrome, Discord, Zoom, Teams)
```

---

## 3. Versioned IPC Protocol Specification (v2)

### Shared Memory Objects
- **Shared Memory Mapping**: `Global\PhoneCam.VirtualCamera.Frames` (Fallback: `Local\PhoneCamVirtualCameraSharedMemory`)
- **Mutex**: `Global\PhoneCam.VirtualCamera.Mutex`
- **Frame Ready Event**: `Global\PhoneCam.VirtualCamera.FrameReady`

### Security Descriptor & ACLs
Shared memory, mutex, and event handles are initialized with explicit Security Descriptors granting `GENERIC_ALL` to:
- `NT AUTHORITY\SYSTEM`
- `NT AUTHORITY\LOCAL SERVICE` (Windows Frame Server host process `FrameServer.exe`)
- `BUILTIN\Administrators`
- Current Interactive User SID (`CONSOLE_LOGON` / Interactive Token)

### Header Layout (`VirtualCameraSharedHeader`)
```cpp
enum class IpcPixelFormat : uint32_t {
    Unknown = 0,
    BGRA32  = 1,
    NV12    = 2,
    YUY2    = 3
};

#pragma pack(push, 1)
struct VirtualCameraSharedHeader {
    uint32_t magic;            // 0x50435643 ("PCVC")
    uint32_t version;          // 2
    uint32_t headerSize;       // sizeof(VirtualCameraSharedHeader)
    uint32_t width;            // Frame width in pixels
    uint32_t height;           // Frame height in pixels
    uint32_t pixelFormat;      // IpcPixelFormat enum value
    uint32_t fpsNum;           // Rational FPS numerator (e.g. 60)
    uint32_t fpsDen;           // Rational FPS denominator (e.g. 1)
    uint32_t planeCount;       // Number of color planes (1 for BGRA32/YUY2, 2 for NV12)
    uint32_t planeStride[4];   // Stride in bytes for each plane
    uint32_t planeOffset[4];   // Byte offset from start of payload buffer for each plane
    uint32_t planeSize[4];     // Byte size of each plane data
    uint64_t sequence;         // Monotonic frame counter
    int64_t  timestampNs;      // Media Foundation timestamp in 100ns units
    uint32_t writeIndex;       // Active slot index being written (0, 1, or 2)
    uint32_t lastReadyIndex;   // Latest completely written frame slot index (0, 1, or 2)
    uint32_t isActive;         // 1 if receiver streaming active, 0 if offline
};
#pragma pack(pop)
```

---

## 4. Diagnostic Logging System

Both `phonecam-receiver.exe` and `phonecam-mf-source.log` write structured diagnostic log lines to:
`C:\ProgramData\PhoneCam\phonecam_mf_source.log` and stdout.

### Log Format Specification
`[HH:MM:SS.mmm][PID <pid>][TID <tid>][SID <session_id>][<module>] <message> [HRESULT: 0xXXXX (Name)]`

Example:
`[22:35:10.123][PID 4512][TID 8920][SID 0][phonecam-mf-source] Stream::RequestSample delivered frame seq=1420 width=1920 height=1080 format=NV12 stride=1920 size=3110400 ts=1420000000 dur=333333 [HRESULT: 0x00000000 (S_OK)]`

Logging guarantees:
- Safe across interactive user session (Session 1+) and Windows Frame Server (`Session 0`).
- Absolutely no raw video pixel data written to logs.
- Automatic HRESULT code translation to human-readable error names.

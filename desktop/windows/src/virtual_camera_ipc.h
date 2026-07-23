#pragma once

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sddl.h>
#endif

#include <cstdint>
#include <vector>
#include <string>
#include <cstring>
#include <iostream>

#pragma comment(lib, "advapi32.lib")

namespace phonecam {

constexpr uint32_t kVirtualCameraIpcMagic = 0x50435643; // "PCVC"
constexpr uint32_t kVirtualCameraIpcVersion = 2;

constexpr wchar_t kVirtualCameraSharedMemName[] = L"Global\\PhoneCam.VirtualCamera.Frames";
constexpr wchar_t kVirtualCameraMutexName[]     = L"Global\\PhoneCam.VirtualCamera.Mutex";
constexpr wchar_t kVirtualCameraEventName[]     = L"Global\\PhoneCam.VirtualCamera.FrameReady";

enum class IpcPixelFormat : uint32_t {
  Unknown = 0,
  BGRA32  = 1,
  NV12    = 2,
  YUY2    = 3
};

constexpr size_t kNumIpcSlots = 3;
constexpr size_t kMaxSlotFrameSize = 3840 * 2160 * 4; // Max 4K BGRA

#pragma pack(push, 1)
struct VirtualCameraSharedHeader {
  uint32_t magic;            // kVirtualCameraIpcMagic
  uint32_t version;          // kVirtualCameraIpcVersion (2)
  uint32_t headerSize;       // sizeof(VirtualCameraSharedHeader)
  uint32_t width;            // Frame width in pixels
  uint32_t height;           // Frame height in pixels
  uint32_t pixelFormat;      // IpcPixelFormat (BGRA32=1, NV12=2, YUY2=3)
  uint32_t fpsNum;           // Rational FPS numerator (e.g. 30 or 60)
  uint32_t fpsDen;           // Rational FPS denominator (e.g. 1)
  uint32_t planeCount;       // Number of planes (1 for BGRA32/YUY2, 2 for NV12)
  uint32_t planeStride[4];   // Stride in bytes for each plane
  uint32_t planeOffset[4];   // Offset in bytes within the slot for each plane
  uint32_t planeSize[4];     // Byte size of each plane
  uint64_t sequence;         // Monotonic frame counter
  int64_t  timestampHns;     // Media Foundation timestamp in 100ns units
  uint32_t activeSlot;       // Index (0..2) of the latest completed slot
  uint32_t isActive;         // 1 if receiver is streaming, 0 if offline
  uint32_t slotSize;         // Allocated size per slot (kMaxSlotFrameSize)
};
#pragma pack(pop)

constexpr size_t kTotalSharedMemSize = sizeof(VirtualCameraSharedHeader) + (kNumIpcSlots * kMaxSlotFrameSize);

inline SECURITY_ATTRIBUTES* getExplicitSecurityAttributes(SECURITY_ATTRIBUTES* sa) {
  if (!sa) return nullptr;
  PSECURITY_DESCRIPTOR pSD = nullptr;
  // D:(A;;GA;;;SY)(A;;GA;;;LS)(A;;GA;;;BA)(A;;GA;;;WD) -> Full access to SYSTEM, LOCAL SERVICE, Admins, Everyone
  if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
          L"D:(A;;GA;;;SY)(A;;GA;;;LS)(A;;GA;;;BA)(A;;GA;;;WD)",
          SDDL_REVISION_1, &pSD, nullptr)) {
    sa->nLength = sizeof(SECURITY_ATTRIBUTES);
    sa->lpSecurityDescriptor = pSD;
    sa->bInheritHandle = FALSE;
    return sa;
  }
  return nullptr;
}

inline void freeSecurityAttributes(SECURITY_ATTRIBUTES* sa) {
  if (sa && sa->lpSecurityDescriptor) {
    LocalFree(sa->lpSecurityDescriptor);
    sa->lpSecurityDescriptor = nullptr;
  }
}

class VirtualCameraIpcWriter {
public:
  VirtualCameraIpcWriter() = default;
  ~VirtualCameraIpcWriter() { close(); }

  bool open() {
    SECURITY_ATTRIBUTES sa{};
    SECURITY_ATTRIBUTES* pSa = getExplicitSecurityAttributes(&sa);

    hMutex_ = CreateMutexW(pSa, FALSE, kVirtualCameraMutexName);
    hEvent_ = CreateEventW(pSa, TRUE, FALSE, kVirtualCameraEventName);
    hMapFile_ = CreateFileMappingW(
        INVALID_HANDLE_VALUE,
        pSa,
        PAGE_READWRITE,
        0,
        static_cast<DWORD>(kTotalSharedMemSize),
        kVirtualCameraSharedMemName);

    if (!hMapFile_) {
      hMapFile_ = CreateFileMappingW(
          INVALID_HANDLE_VALUE,
          pSa,
          PAGE_READWRITE,
          0,
          static_cast<DWORD>(kTotalSharedMemSize),
          L"Local\\PhoneCamVirtualCameraSharedMemory");
    }

    freeSecurityAttributes(&sa);
    if (!hMapFile_) return false;

    pBuffer_ = MapViewOfFile(hMapFile_, FILE_MAP_ALL_ACCESS, 0, 0, kTotalSharedMemSize);
    if (!pBuffer_) return false;

    // Initialize header defaults if fresh mapping
    VirtualCameraSharedHeader* pHeader = static_cast<VirtualCameraSharedHeader*>(pBuffer_);
    if (pHeader->magic != kVirtualCameraIpcMagic || pHeader->version != kVirtualCameraIpcVersion) {
      memset(pBuffer_, 0, sizeof(VirtualCameraSharedHeader));
      pHeader->magic = kVirtualCameraIpcMagic;
      pHeader->version = kVirtualCameraIpcVersion;
      pHeader->headerSize = sizeof(VirtualCameraSharedHeader);
      pHeader->slotSize = static_cast<uint32_t>(kMaxSlotFrameSize);
    }
    return true;
  }

  bool writeFrameEx(
      uint32_t width,
      uint32_t height,
      IpcPixelFormat format,
      uint32_t fpsNum,
      uint32_t fpsDen,
      uint32_t planeCount,
      const uint32_t strides[4],
      const uint32_t sizes[4],
      const uint8_t* planeBuffers[4],
      uint64_t sequence,
      int64_t timestampHns) {

    if (!pBuffer_ || !hMutex_) return false;

    uint32_t totalDataSize = 0;
    for (uint32_t i = 0; i < planeCount; ++i) {
      totalDataSize += sizes[i];
    }
    if (totalDataSize > kMaxSlotFrameSize) return false;

    DWORD waitResult = WaitForSingleObject(hMutex_, 50);
    if (waitResult != WAIT_OBJECT_0 && waitResult != WAIT_ABANDONED) return false;

    VirtualCameraSharedHeader* pHeader = static_cast<VirtualCameraSharedHeader*>(pBuffer_);

    // Determine target slot (round robin 0, 1, 2)
    uint32_t targetSlot = (pHeader->activeSlot + 1) % kNumIpcSlots;

    uint8_t* pSlotStart = static_cast<uint8_t*>(pBuffer_) + sizeof(VirtualCameraSharedHeader) + (targetSlot * kMaxSlotFrameSize);

    uint32_t currentOffset = 0;
    pHeader->magic = kVirtualCameraIpcMagic;
    pHeader->version = kVirtualCameraIpcVersion;
    pHeader->headerSize = sizeof(VirtualCameraSharedHeader);
    pHeader->width = width;
    pHeader->height = height;
    pHeader->pixelFormat = static_cast<uint32_t>(format);
    pHeader->fpsNum = fpsNum;
    pHeader->fpsDen = fpsDen > 0 ? fpsDen : 1;
    pHeader->planeCount = planeCount;
    pHeader->sequence = sequence;
    pHeader->timestampHns = timestampHns;
    pHeader->isActive = 1;
    pHeader->slotSize = static_cast<uint32_t>(kMaxSlotFrameSize);

    for (uint32_t i = 0; i < 4; ++i) {
      if (i < planeCount && planeBuffers[i] && sizes[i] > 0) {
        pHeader->planeStride[i] = strides[i];
        pHeader->planeSize[i] = sizes[i];
        pHeader->planeOffset[i] = currentOffset;
        memcpy(pSlotStart + currentOffset, planeBuffers[i], sizes[i]);
        currentOffset += sizes[i];
      } else {
        pHeader->planeStride[i] = 0;
        pHeader->planeSize[i] = 0;
        pHeader->planeOffset[i] = 0;
      }
    }

    // Mark targetSlot as the latest active complete frame slot
    pHeader->activeSlot = targetSlot;

    ReleaseMutex(hMutex_);
    if (hEvent_) SetEvent(hEvent_);
    return true;
  }

  bool writeFrame(int width, int height, int fps, bool isNv12, uint64_t sequence, int64_t timestampNs, const uint8_t* pData, size_t dataSize) {
    uint32_t w = static_cast<uint32_t>(width);
    uint32_t h = static_cast<uint32_t>(height);
    IpcPixelFormat format = isNv12 ? IpcPixelFormat::NV12 : IpcPixelFormat::BGRA32;
    uint32_t stride = isNv12 ? w : (w * 4);
    uint32_t size = static_cast<uint32_t>(dataSize);
    const uint8_t* planes[4] = { pData, nullptr, nullptr, nullptr };
    uint32_t strides[4] = { stride, 0, 0, 0 };
    uint32_t sizes[4] = { size, 0, 0, 0 };
    return writeFrameEx(w, h, format, static_cast<uint32_t>(fps), 1, 1, strides, sizes, planes, sequence, timestampNs);
  }

  void markOffline() {
    if (!pBuffer_ || !hMutex_) return;
    DWORD waitResult = WaitForSingleObject(hMutex_, 50);
    if (waitResult == WAIT_OBJECT_0 || waitResult == WAIT_ABANDONED) {
      VirtualCameraSharedHeader* pHeader = static_cast<VirtualCameraSharedHeader*>(pBuffer_);
      pHeader->isActive = 0;
      ReleaseMutex(hMutex_);
    }
  }

  void close() {
    if (pBuffer_) { UnmapViewOfFile(pBuffer_); pBuffer_ = nullptr; }
    if (hMapFile_) { CloseHandle(hMapFile_); hMapFile_ = nullptr; }
    if (hMutex_) { CloseHandle(hMutex_); hMutex_ = nullptr; }
    if (hEvent_) { CloseHandle(hEvent_); hEvent_ = nullptr; }
  }

private:
  HANDLE hMapFile_ = nullptr;
  void* pBuffer_ = nullptr;
  HANDLE hMutex_ = nullptr;
  HANDLE hEvent_ = nullptr;
};

class VirtualCameraIpcReader {
public:
  VirtualCameraIpcReader() = default;
  ~VirtualCameraIpcReader() { close(); }

  bool open() {
    hMutex_ = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, kVirtualCameraMutexName);
    if (!hMutex_) {
      hMutex_ = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, L"Local\\PhoneCamVirtualCameraMutex");
    }

    hEvent_ = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, kVirtualCameraEventName);
    if (!hEvent_) {
      hEvent_ = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, L"Local\\PhoneCamVirtualCameraEvent");
    }

    hMapFile_ = OpenFileMappingW(FILE_MAP_READ, FALSE, kVirtualCameraSharedMemName);
    if (!hMapFile_) {
      hMapFile_ = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Local\\PhoneCamVirtualCameraSharedMemory");
    }
    if (!hMapFile_) return false;

    pBuffer_ = MapViewOfFile(hMapFile_, FILE_MAP_READ, 0, 0, kTotalSharedMemSize);
    return pBuffer_ != nullptr;
  }

  bool waitForFrame(DWORD timeoutMs) {
    if (!hEvent_) return false;
    DWORD res = WaitForSingleObject(hEvent_, timeoutMs);
    return (res == WAIT_OBJECT_0);
  }

  bool readLatestFrame(VirtualCameraSharedHeader& outHeader, std::vector<uint8_t>& outPlaneData) {
    if (!pBuffer_ || !hMutex_) return false;

    DWORD waitResult = WaitForSingleObject(hMutex_, 50);
    if (waitResult != WAIT_OBJECT_0 && waitResult != WAIT_ABANDONED) return false;

    const VirtualCameraSharedHeader* pHeader = static_cast<const VirtualCameraSharedHeader*>(pBuffer_);
    if (pHeader->magic != kVirtualCameraIpcMagic || pHeader->version != kVirtualCameraIpcVersion) {
      ReleaseMutex(hMutex_);
      return false;
    }

    outHeader = *pHeader;
    uint32_t slot = pHeader->activeSlot % kNumIpcSlots;

    uint32_t totalDataSize = 0;
    for (uint32_t i = 0; i < pHeader->planeCount; ++i) {
      totalDataSize += pHeader->planeSize[i];
    }

    if (totalDataSize > 0 && totalDataSize <= kMaxSlotFrameSize) {
      outPlaneData.resize(totalDataSize);
      const uint8_t* pSlotStart = static_cast<const uint8_t*>(pBuffer_) + sizeof(VirtualCameraSharedHeader) + (slot * kMaxSlotFrameSize);
      memcpy(outPlaneData.data(), pSlotStart, totalDataSize);
    } else {
      outPlaneData.clear();
    }

    ReleaseMutex(hMutex_);
    return true;
  }

  void close() {
    if (pBuffer_) { UnmapViewOfFile(pBuffer_); pBuffer_ = nullptr; }
    if (hMapFile_) { CloseHandle(hMapFile_); hMapFile_ = nullptr; }
    if (hMutex_) { CloseHandle(hMutex_); hMutex_ = nullptr; }
    if (hEvent_) { CloseHandle(hEvent_); hEvent_ = nullptr; }
  }

private:
  HANDLE hMapFile_ = nullptr;
  const void* pBuffer_ = nullptr;
  HANDLE hMutex_ = nullptr;
  HANDLE hEvent_ = nullptr;
};

} // namespace phonecam

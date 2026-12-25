#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <shlwapi.h>
#include <ks.h>
#include <ksproxy.h>
#include <ksmedia.h>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>
#include <iostream>
#include <cstdarg>
#include <cstdio>
#include <algorithm>

#include "frame_fit.h"
#include "virtual_camera_ipc.h"

#ifndef MF_E_MEDIA_STREAM_NOT_STARTED
#define MF_E_MEDIA_STREAM_NOT_STARTED ((HRESULT)0xC00D3E85L)
#endif

#ifndef MF_E_INVALID_STATE_TRANSITION
#define MF_E_INVALID_STATE_TRANSITION ((HRESULT)0xC00D36B2L)
#endif

// Win10 1803+. Fall back gracefully on older SDKs/OSes.
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "mfsensorgroup.lib")

// CLSID: {1BF2F2F1-5C41-4C0B-B53B-B606627B60F3}
static const GUID CLSID_PhoneCamVirtualCameraSource = 
{ 0x1bf2f2f1, 0x5c41, 0x4c0b, { 0xb5, 0x3b, 0xb6, 0x06, 0x62, 0x7b, 0x60, 0xf3 } };

// MF_DEVICESTREAM_STREAM_CATEGORY must be the KS PINNAME_VIDEO_CAPTURE
// {FB6C4281-0353-11d1-905F-0000C0CC16BA}, NOT the DirectShow PIN_CATEGORY_CAPTURE
// {...C0420430}. They share the first 10 bytes but differ in the node. Using the
// DirectShow GUID made Frame Server categorize our stream as UNSUPPORTED, so
// MediaFrameSourceGroup / Windows Camera reported "no video stream" (0xC00DABE7)
// even though SourceReader and IMFCaptureEngine tolerated it.
static const GUID PIN_CATEGORY_CAPTURE_GUID =
{ 0xfb6c4281, 0x0353, 0x11d1, { 0x90, 0x5f, 0x00, 0x00, 0xc0, 0xcc, 0x16, 0xba } };

static const GUID IID_IKsControl_GUID = 
{ 0x28f470d2, 0xb2b2, 0x11d1, { 0xa5, 0x64, 0x00, 0x00, 0xf8, 0x75, 0x4d, 0xa1 } };

static const GUID IID_IKsPropertySet_GUID = 
{ 0x28f54685, 0x06fd, 0x11d2, { 0xb2, 0x7a, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96 } };

static const GUID MF_SD_VIDEO_MAX_INITIAL_BITRATE_GUID = 
{ 0x2744b50f, 0x65b2, 0x4eac, { 0x8f, 0x1d, 0x89, 0x51, 0x23, 0xa1, 0xb2, 0xd5 } };

static const GUID MF_EVENT_START_PRESENTATION_DESCRIPTOR_GUID = 
{ 0x51731149, 0x1628, 0x433e, { 0x82, 0xc3, 0x28, 0xf7, 0x96, 0x5e, 0x92, 0x37 } };

static const GUID MF_DEVICESTREAM_IMAGE_STREAM_GUID = 
{ 0x052a3ba8, 0xbdc5, 0x43ba, { 0xab, 0x7b, 0xcc, 0x59, 0x29, 0xbe, 0x35, 0x77 } };

#ifndef MAKEFOURCC
#define MAKEFOURCC(ch0, ch1, ch2, ch3) \
    ((DWORD)(BYTE)(ch0) | ((DWORD)(BYTE)(ch1) << 8) | \
    ((DWORD)(BYTE)(ch2) << 16) | ((DWORD)(BYTE)(ch3) << 24))
#endif

static const wchar_t* kClsidString = L"{1BF2F2F1-5C41-4C0B-B53B-B606627B60F3}";
static const wchar_t* kFriendlyName = L"PhoneCam Virtual Camera Source";

static std::atomic<ULONG> g_cRefModule(0);
static HINSTANCE g_hModule = nullptr;

namespace {

std::string GuidToStr(REFGUID guid) {
  wchar_t buf[40] = {0};
  StringFromGUID2(guid, buf, 40);
  std::wstring wStr(buf);
  return std::string(wStr.begin(), wStr.end());
}

const char* GetIidName(REFGUID guid) {
  if (guid == IID_IUnknown) return "IUnknown";
  if (guid == IID_IClassFactory) return "IClassFactory";
  if (guid == IID_IMFMediaEventGenerator) return "IMFMediaEventGenerator";
  if (guid == IID_IMFMediaSource) return "IMFMediaSource";
  if (guid == IID_IMFMediaSourceEx) return "IMFMediaSourceEx";
  if (guid == IID_IMFGetService) return "IMFGetService";
  if (guid == IID_IKsControl_GUID) return "IKsControl";
  if (guid == IID_IMFMediaStream) return "IMFMediaStream";
  if (guid == IID_IMFMediaStream2) return "IMFMediaStream2";
  if (guid == IID_IMFAttributes) return "IMFAttributes";
  if (guid == IID_IMFQualityAdvise) return "IMFQualityAdvise";
  if (guid == IID_IMFRealTimeClientEx) return "IMFRealTimeClientEx";
  return "UNKNOWN_IID";
}

void LogMF(const char* fmt, ...) {
  char buf[1024];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);

  DWORD pid = GetCurrentProcessId();
  DWORD tid = GetCurrentThreadId();
  DWORD sid = 0;
  ProcessIdToSessionId(pid, &sid);

  wchar_t modPath[MAX_PATH] = {0};
  GetModuleFileNameW(nullptr, modPath, MAX_PATH);
  std::wstring wMod(modPath);
  std::string sMod(wMod.begin(), wMod.end());
  size_t lastSlash = sMod.find_last_of("\\/");
  if (lastSlash != std::string::npos) sMod = sMod.substr(lastSlash + 1);

  SYSTEMTIME st;
  GetLocalTime(&st);

  char line[1280];
  snprintf(line, sizeof(line), "[%02d:%02d:%02d.%03d][PID %lu][TID %lu][SID %lu][%s] %s\n",
           st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
           pid, tid, sid, sMod.c_str(), buf);

  FILE* f = _wfopen(L"C:\\ProgramData\\PhoneCam\\phonecam_mf_source.log", L"a");
  if (f) {
    fputs(line, f);
    fclose(f);
  }
}

// Convert BGRA32 -> NV12
void ConvertBgraToNv12(const uint8_t* bgra, uint8_t* nv12, int width, int height, int bgraStride, int nv12YStride) {
  uint8_t* yPlane = nv12;
  uint8_t* uvPlane = nv12 + (nv12YStride * height);
  int uvStride = nv12YStride;

  for (int y = 0; y < height; ++y) {
    const uint8_t* bgraRow = bgra + (y * bgraStride);
    uint8_t* yRow = yPlane + (y * nv12YStride);

    for (int x = 0; x < width; ++x) {
      uint8_t b = bgraRow[x * 4 + 0];
      uint8_t g = bgraRow[x * 4 + 1];
      uint8_t r = bgraRow[x * 4 + 2];

      int yVal = ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16;
      yRow[x] = static_cast<uint8_t>(std::clamp(yVal, 0, 255));
    }

    if (y % 2 == 0) {
      uint8_t* uvRow = uvPlane + ((y / 2) * uvStride);
      for (int x = 0; x < width; x += 2) {
        uint8_t b = bgraRow[x * 4 + 0];
        uint8_t g = bgraRow[x * 4 + 1];
        uint8_t r = bgraRow[x * 4 + 2];

        int uVal = ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128;
        int vVal = ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128;

        uvRow[x + 0] = static_cast<uint8_t>(std::clamp(uVal, 0, 255));
        uvRow[x + 1] = static_cast<uint8_t>(std::clamp(vVal, 0, 255));
      }
    }
  }
}

// Convert BGRA32 -> YUY2
void ConvertBgraToYuy2(const uint8_t* bgra, uint8_t* yuy2, int width, int height, int bgraStride, int yuy2Stride) {
  for (int y = 0; y < height; ++y) {
    const uint8_t* bgraRow = bgra + (y * bgraStride);
    uint8_t* yuy2Row = yuy2 + (y * yuy2Stride);

    for (int x = 0; x < width; x += 2) {
      uint8_t b0 = bgraRow[x * 4 + 0];
      uint8_t g0 = bgraRow[x * 4 + 1];
      uint8_t r0 = bgraRow[x * 4 + 2];

      uint8_t b1 = bgraRow[(x + 1) * 4 + 0];
      uint8_t g1 = bgraRow[(x + 1) * 4 + 1];
      uint8_t r1 = bgraRow[(x + 1) * 4 + 2];

      int y0 = ((66 * r0 + 129 * g0 + 25 * b0 + 128) >> 8) + 16;
      int y1 = ((66 * r1 + 129 * g1 + 25 * b1 + 128) >> 8) + 16;

      int u = (((-38 * r0 - 74 * g0 + 112 * b0 + 128) + (-38 * r1 - 74 * g1 + 112 * b1 + 128)) >> 9) + 128;
      int v = (((112 * r0 - 94 * g0 - 18 * b0 + 128) + (112 * r1 - 94 * g1 - 18 * b1 + 128)) >> 9) + 128;

      yuy2Row[x * 2 + 0] = static_cast<uint8_t>(std::clamp(y0, 0, 255));
      yuy2Row[x * 2 + 1] = static_cast<uint8_t>(std::clamp(u, 0, 255));
      yuy2Row[x * 2 + 2] = static_cast<uint8_t>(std::clamp(y1, 0, 255));
      yuy2Row[x * 2 + 3] = static_cast<uint8_t>(std::clamp(v, 0, 255));
    }
  }
}

// Downsample 4K -> 1080p BGRA32
void DownsampleBgra4KTo1080p(const uint8_t* src, uint8_t* dst, int srcStride) {
  const int dstWidth = 1920;
  const int dstHeight = 1080;
  const int dstStride = 1920 * 4;

  for (int y = 0; y < dstHeight; ++y) {
    const uint8_t* srcRow0 = src + (y * 2 * srcStride);
    const uint8_t* srcRow1 = src + ((y * 2 + 1) * srcStride);
    uint8_t* dstRow = dst + (y * dstStride);

    for (int x = 0; x < dstWidth; ++x) {
      int px = x * 2;
      for (int c = 0; c < 4; ++c) {
        int sum = srcRow0[px * 4 + c] + srcRow0[(px + 1) * 4 + c] +
                  srcRow1[px * 4 + c] + srcRow1[(px + 1) * 4 + c];
        dstRow[x * 4 + c] = static_cast<uint8_t>(sum / 4);
      }
    }
  }
}

IMFMediaBuffer* CreateVideo2DBuffer(DWORD width, DWORD height, REFGUID subtype) {
  IMFMediaBuffer* pBuffer = nullptr;
  DWORD fourcc = 0;
  DWORD bufSize = 0;

  if (subtype == MFVideoFormat_NV12) {
    fourcc = MAKEFOURCC('N', 'V', '1', '2');
    bufSize = width * height * 3 / 2;
  } else if (subtype == MFVideoFormat_YUY2) {
    fourcc = MAKEFOURCC('Y', 'U', 'Y', '2');
    bufSize = width * height * 2;
  } else if (subtype == MFVideoFormat_RGB32 || subtype == MFVideoFormat_ARGB32) {
    fourcc = 21; // D3DFMT_A8R8G8B8
    bufSize = width * height * 4;
  }

  HRESULT hr = E_FAIL;
  if (fourcc != 0) {
    hr = MFCreate2DMediaBuffer(width, height, fourcc, FALSE, &pBuffer);
  }
  if (FAILED(hr) || !pBuffer) {
    if (bufSize == 0) bufSize = width * height * 4;
    MFCreateMemoryBuffer(bufSize, &pBuffer);
  }
  return pBuffer;
}

} // namespace

namespace phonecam {

class PhoneCamVirtualMediaStream : public IMFMediaStream2 {
public:
  PhoneCamVirtualMediaStream(IMFMediaSource* pSource, IMFStreamDescriptor* pSD)
      : pSource_(pSource), pSD_(pSD) {
    LogMF("Stream::Ctor creating stream object");
    if (pSource_) pSource_->AddRef();
    if (pSD_) pSD_->AddRef();
    MFCreateEventQueue(&pEventQueue_);
    MFCreateAttributes(&pStreamAttributes_, 4);
    if (pStreamAttributes_) {
      pStreamAttributes_->SetUINT32(MF_DEVICESTREAM_STREAM_ID, 0);
      pStreamAttributes_->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, 1);
      pStreamAttributes_->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, PIN_CATEGORY_CAPTURE_GUID);
      pStreamAttributes_->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color);
      pStreamAttributes_->SetUINT32(MF_DEVICESTREAM_IMAGE_STREAM_GUID, FALSE);
    }
  }

  virtual ~PhoneCamVirtualMediaStream() {
    LogMF("Stream::Dtor destroying stream object");
    stopThread();
    if (pStreamAttributes_) pStreamAttributes_->Release();
    if (pEventQueue_) { pEventQueue_->Shutdown(); pEventQueue_->Release(); }
    if (pSource_) pSource_->Release();
    if (pSD_) pSD_->Release();
  }

  // IUnknown
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    std::string gStr = GuidToStr(riid);
    const char* name = GetIidName(riid);
    if (riid == IID_IUnknown || riid == IID_IMFMediaEventGenerator || riid == IID_IMFMediaStream || riid == IID_IMFMediaStream2) {
      *ppv = static_cast<IMFMediaStream2*>(this);
      AddRef();
      return S_OK;
    } else if (riid == IID_IMFAttributes) {
      if (pStreamAttributes_) return pStreamAttributes_->QueryInterface(riid, ppv);
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }

  STDMETHODIMP_(ULONG) AddRef() override { return ++cRef_; }
  STDMETHODIMP_(ULONG) Release() override {
    ULONG ref = --cRef_;
    if (ref == 0) delete this;
    return ref;
  }

  // IMFMediaEventGenerator
  STDMETHODIMP GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) override {
    return pEventQueue_ ? pEventQueue_->GetEvent(dwFlags, ppEvent) : E_UNEXPECTED;
  }
  STDMETHODIMP BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) override {
    return pEventQueue_ ? pEventQueue_->BeginGetEvent(pCallback, punkState) : E_UNEXPECTED;
  }
  STDMETHODIMP EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) override {
    return pEventQueue_ ? pEventQueue_->EndGetEvent(pResult, ppEvent) : E_UNEXPECTED;
  }
  STDMETHODIMP QueueEvent(MediaEventType met, REFGUID guidExtendedType, HRESULT hrStatus, const PROPVARIANT* pvValue) override {
    return pEventQueue_ ? pEventQueue_->QueueEventParamVar(met, guidExtendedType, hrStatus, pvValue) : E_UNEXPECTED;
  }

  // IMFMediaStream
  STDMETHODIMP GetMediaSource(IMFMediaSource** ppMediaSource) override {
    if (!ppMediaSource) return E_POINTER;
    if (!pSource_) return E_UNEXPECTED;
    *ppMediaSource = pSource_;
    (*ppMediaSource)->AddRef();
    return S_OK;
  }

  STDMETHODIMP GetStreamDescriptor(IMFStreamDescriptor** ppStreamDescriptor) override {
    if (!ppStreamDescriptor) return E_POINTER;
    if (!pSD_) return E_UNEXPECTED;
    *ppStreamDescriptor = pSD_;
    (*ppStreamDescriptor)->AddRef();
    return S_OK;
  }

  STDMETHODIMP RequestSample(IUnknown* pToken) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!isActive_) return MF_E_MEDIA_STREAM_NOT_STARTED;
    if (pToken) pToken->AddRef();
    tokens_.push_back(pToken);
    return S_OK;
  }

  // IMFMediaStream2
  STDMETHODIMP SetStreamState(MF_STREAM_STATE value) override {
    LogMF("Stream::SetStreamState(%d)", static_cast<int>(value));
    std::lock_guard<std::mutex> lock(mutex_);
    streamState_ = value;
    if (value == MF_STREAM_STATE_RUNNING) {
      isActive_ = true;
      if (!pThread_) {
        stopThread_ = false;
        pThread_ = new std::thread(&PhoneCamVirtualMediaStream::workerThread, this);
      }
    } else if (value == MF_STREAM_STATE_STOPPED) {
      isActive_ = false;
    }
    return S_OK;
  }

  STDMETHODIMP GetStreamState(MF_STREAM_STATE* pValue) override {
    if (!pValue) return E_POINTER;
    std::lock_guard<std::mutex> lock(mutex_);
    *pValue = streamState_;
    return S_OK;
  }

  IMFAttributes* getStreamAttributes() const {
    if (pStreamAttributes_) pStreamAttributes_->AddRef();
    return pStreamAttributes_;
  }

  void setCurrentMediaType(IMFMediaType* pType) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!pType) return;
    pType->GetGUID(MF_MT_SUBTYPE, &selectedSubtype_);
    MFGetAttributeSize(pType, MF_MT_FRAME_SIZE, &selectedWidth_, &selectedHeight_);
    UINT32 num = 30, den = 1;
    MFGetAttributeRatio(pType, MF_MT_FRAME_RATE, &num, &den);
    selectedFpsNum_ = num;
    selectedFpsDen_ = den > 0 ? den : 1;
    LogMF("Stream::setCurrentMediaType: %dx%d @ %d/%d FPS, Subtype: %s",
          selectedWidth_, selectedHeight_, selectedFpsNum_, selectedFpsDen_, GuidToStr(selectedSubtype_).c_str());
  }

  void startStream(const PROPVARIANT* pvarStartPosition) {
    LogMF("Stream::startStream called");
    std::lock_guard<std::mutex> lock(mutex_);
    isActive_ = true;
    streamState_ = MF_STREAM_STATE_RUNNING;
    if (pEventQueue_) {
      PROPVARIANT var;
      PropVariantInit(&var);
      if (pvarStartPosition) {
        PropVariantCopy(&var, pvarStartPosition);
      }
      pEventQueue_->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, &var);
      PropVariantClear(&var);
    }
    if (!pThread_) {
      stopThread_ = false;
      pThread_ = new std::thread(&PhoneCamVirtualMediaStream::workerThread, this);
    }
  }

  void stopStream() {
    LogMF("Stream::stopStream called");
    std::lock_guard<std::mutex> lock(mutex_);
    isActive_ = false;
    streamState_ = MF_STREAM_STATE_STOPPED;
    if (pEventQueue_) {
      PROPVARIANT var;
      PropVariantInit(&var);
      pEventQueue_->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, &var);
    }
  }

  void stopThread() {
    LogMF("Stream::stopThread called");
    stopThread_ = true;
    if (pThread_) {
      if (pThread_->joinable()) pThread_->join();
      delete pThread_;
      pThread_ = nullptr;
    }
  }

private:
  void workerThread() {
    LogMF("Stream::workerThread started with IPC integration");
    VirtualCameraIpcReader ipcReader;
    bool ipcOpen = ipcReader.open();
    uint64_t lastIpcOpenAttemptFrame = 0;
    bool loggedIpcConnected = false;

    uint64_t frameCounter = 0;
    LONGLONG lastEmitHns = 0;
    std::vector<uint8_t> ipcData;
    std::vector<uint8_t> downsampleBuffer;
    std::vector<uint8_t> scaleBuffer;

    // High-resolution waitable timer for accurate frame pacing. std::this_thread::
    // sleep_for rounds up to the ~15.6 ms scheduler tick, which turned a 33.3 ms
    // (30 fps) target into ~46.9 ms → only 21.6 fps delivered. A high-resolution
    // timer waits with sub-millisecond accuracy so we hit the real target rate.
    HANDLE hPaceTimer = CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!hPaceTimer) {
      // Older OS without high-resolution flag: fall back to a normal timer.
      hPaceTimer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    }

    while (!stopThread_) {
      IUnknown* pToken = nullptr;
      bool hasToken = false;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (isActive_ && !tokens_.empty()) {
          pToken = tokens_.front();
          tokens_.erase(tokens_.begin());
          hasToken = true;
        }
      }

      if (hasToken) {
        uint32_t reqW = 1920;
        uint32_t reqH = 1080;
        uint32_t reqFpsNum = 30;
        uint32_t reqFpsDen = 1;
        GUID reqSubtype = MFVideoFormat_NV12;

        if (pSD_) {
          IMFMediaTypeHandler* pHandler = nullptr;
          if (SUCCEEDED(pSD_->GetMediaTypeHandler(&pHandler)) && pHandler) {
            IMFMediaType* pCurrentType = nullptr;
            if (SUCCEEDED(pHandler->GetCurrentMediaType(&pCurrentType)) && pCurrentType) {
              pCurrentType->GetGUID(MF_MT_SUBTYPE, &reqSubtype);
              MFGetAttributeSize(pCurrentType, MF_MT_FRAME_SIZE, &reqW, &reqH);
              UINT32 num = 30, den = 1;
              if (SUCCEEDED(MFGetAttributeRatio(pCurrentType, MF_MT_FRAME_RATE, &num, &den))) {
                reqFpsNum = num;
                reqFpsDen = den > 0 ? den : 1;
              }
              pCurrentType->Release();
            }
            pHandler->Release();
          }
        }

        uint64_t frameDurationHns = 10000000ULL * reqFpsDen / reqFpsNum;

        // ROOT-CAUSE FIX: timestamp on the live system-clock timeline (QPC-based,
        // 100ns units) and pace to the target frame interval. Previously samples
        // were stamped on a zero-based media timeline (frameCounter * duration) and
        // emitted as fast as tokens arrived (~500 fps). For a LIVE source, Frame
        // Server compares sample times against the presentation clock and drops
        // samples timestamped in the distant past, so out-of-process consumers
        // received ZERO frames even though the worker was "delivering" them.
        LONGLONG nowHns = MFGetSystemTime();
        if (lastEmitHns != 0) {
          LONGLONG targetHns = lastEmitHns + static_cast<LONGLONG>(frameDurationHns);
          LONGLONG waitHns = targetHns - nowHns;
          if (waitHns > 0) {
            if (hPaceTimer) {
              LARGE_INTEGER due;
              due.QuadPart = -waitHns;  // negative = relative, in 100 ns units
              if (SetWaitableTimer(hPaceTimer, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(hPaceTimer, INFINITE);
              }
            } else {
              DWORD sleepMs = static_cast<DWORD>(waitHns / 10000);
              if (sleepMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(sleepMs));
            }
            nowHns = MFGetSystemTime();
          }
        }
        // Guarantee strict monotonicity even across clock hiccups.
        if (nowHns <= lastEmitHns) {
          nowHns = lastEmitHns + static_cast<LONGLONG>(frameDurationHns);
        }
        lastEmitHns = nowHns;
        LONGLONG sampleTimeHns = nowHns;

        // Stage 4: bounded, non-blocking IPC reconnect. The camera is commonly
        // opened by a consumer (Discord, Windows Camera) BEFORE the receiver is
        // started, and the receiver may stop/restart. Retry open() ~once per
        // second until it connects; never block the MF worker while waiting.
        if (!ipcOpen) {
          uint32_t reopenInterval = reqFpsNum / (reqFpsDen ? reqFpsDen : 1);
          if (reopenInterval == 0) reopenInterval = 30;
          if (frameCounter - lastIpcOpenAttemptFrame >= reopenInterval) {
            lastIpcOpenAttemptFrame = frameCounter;
            ipcReader.close();          // release any partial handles before retry
            ipcOpen = ipcReader.open();
            if (ipcOpen && !loggedIpcConnected) {
              LogMF("Stream::workerThread IPC connected to receiver shared memory");
              loggedIpcConnected = true;
            }
          }
        }

        VirtualCameraSharedHeader header{};
        bool gotRealFrame = ipcOpen && ipcReader.readLatestFrame(header, ipcData);

        IMFSample* pSample = nullptr;
        if (SUCCEEDED(MFCreateSample(&pSample))) {
          IMFMediaBuffer* pBuffer = CreateVideo2DBuffer(reqW, reqH, reqSubtype);

          if (pBuffer) {
            BYTE* pDst = nullptr;
            DWORD maxLen = 0, curLen = 0;
            LONG dstPitch = 0;
            IMF2DBuffer* p2d = nullptr;
            bool locked2D = false;

            // Stage 8: honor the buffer's real row pitch. MFCreate2DMediaBuffer
            // pads scanlines up to an alignment (often 64/256 B), so the actual
            // pitch can exceed width*bpp. A flat memcpy that assumes tight packing
            // shears the image for 4K and any width whose stride gets padded.
            // Lock2D hands back the true pitch; fall back to a flat Lock (rows
            // are then tightly packed) when the 2D interface is unavailable.
            if (SUCCEEDED(pBuffer->QueryInterface(IID_PPV_ARGS(&p2d))) && p2d &&
                SUCCEEDED(p2d->Lock2D(&pDst, &dstPitch)) && pDst) {
              locked2D = true;
            } else {
              if (p2d) { p2d->Release(); p2d = nullptr; }
              pDst = nullptr;
            }
            if (!locked2D) {
              if (!(SUCCEEDED(pBuffer->Lock(&pDst, &maxLen, &curLen)) && pDst)) {
                pDst = nullptr;
              }
            }

            if (pDst) {
              // Destination row pitch per plane. NV12's Y and UV planes share the
              // same pitch; the UV plane starts at pitch*height.
              const LONG pitchRGB  = locked2D ? dstPitch : static_cast<LONG>(reqW) * 4;
              const LONG pitchNV12 = locked2D ? dstPitch : static_cast<LONG>(reqW);
              const LONG pitchYUY2 = locked2D ? dstPitch : static_cast<LONG>(reqW) * 2;

              // A header that claims more BGRA pixels than were published shows the placeholder.
              const bool shortBgra = header.pixelFormat == static_cast<uint32_t>(IpcPixelFormat::BGRA32) &&
                  !HoldsBgraFrame(header.width, header.height, ipcData.size());

              if (gotRealFrame && header.isActive && !ipcData.empty() && header.width > 0 && header.height > 0 && !shortBgra) {
                const uint8_t* pSrc = ipcData.data();
                uint32_t srcW = header.width;
                uint32_t srcH = header.height;

                // Handle downscaling 4K -> 1080p if requested by consumer
                if (srcW == 3840 && srcH == 2160 && reqW == 1920 && reqH == 1080 && header.pixelFormat == static_cast<uint32_t>(IpcPixelFormat::BGRA32)) {
                  downsampleBuffer.resize(1920 * 1080 * 4);
                  DownsampleBgra4KTo1080p(pSrc, downsampleBuffer.data(), srcW * 4);
                  pSrc = downsampleBuffer.data();
                  srcW = 1920;
                  srcH = 1080;
                }

                // The consumer picks the size; the receiver may publish another one.
                if (header.pixelFormat == static_cast<uint32_t>(IpcPixelFormat::BGRA32)) {
                  FitBgraToRequest(pSrc, srcW, srcH, reqW, reqH, scaleBuffer);
                }

                if (reqSubtype == MFVideoFormat_RGB32 || reqSubtype == MFVideoFormat_ARGB32) {
                  if (header.pixelFormat == static_cast<uint32_t>(IpcPixelFormat::BGRA32) && srcW == reqW && srcH == reqH) {
                    for (uint32_t y = 0; y < reqH; ++y)
                      memcpy(pDst + static_cast<size_t>(y) * pitchRGB,
                             pSrc + static_cast<size_t>(y) * srcW * 4,
                             static_cast<size_t>(reqW) * 4);
                  } else {
                    for (uint32_t y = 0; y < reqH; ++y)
                      memset(pDst + static_cast<size_t>(y) * pitchRGB, 128, static_cast<size_t>(reqW) * 4);
                  }
                } else if (reqSubtype == MFVideoFormat_NV12) {
                  if (header.pixelFormat == static_cast<uint32_t>(IpcPixelFormat::NV12) && srcW == reqW && srcH == reqH) {
                    for (uint32_t y = 0; y < reqH; ++y)  // Y plane
                      memcpy(pDst + static_cast<size_t>(y) * pitchNV12,
                             pSrc + static_cast<size_t>(y) * srcW, reqW);
                    BYTE* dstUV = pDst + static_cast<size_t>(pitchNV12) * reqH;
                    const uint8_t* srcUV = pSrc + static_cast<size_t>(srcW) * srcH;
                    for (uint32_t y = 0; y < reqH / 2; ++y)  // interleaved UV plane
                      memcpy(dstUV + static_cast<size_t>(y) * pitchNV12,
                             srcUV + static_cast<size_t>(y) * srcW, reqW);
                  } else if (header.pixelFormat == static_cast<uint32_t>(IpcPixelFormat::BGRA32)) {
                    ConvertBgraToNv12(pSrc, pDst, reqW, reqH, srcW * 4, pitchNV12);
                  } else {
                    for (uint32_t y = 0; y < reqH; ++y)
                      memset(pDst + static_cast<size_t>(y) * pitchNV12, 40, reqW);
                    BYTE* dstUV = pDst + static_cast<size_t>(pitchNV12) * reqH;
                    for (uint32_t y = 0; y < reqH / 2; ++y)
                      memset(dstUV + static_cast<size_t>(y) * pitchNV12, 128, reqW);
                  }
                } else if (reqSubtype == MFVideoFormat_YUY2) {
                  if (header.pixelFormat == static_cast<uint32_t>(IpcPixelFormat::BGRA32)) {
                    ConvertBgraToYuy2(pSrc, pDst, reqW, reqH, srcW * 4, pitchYUY2);
                  } else {
                    for (uint32_t y = 0; y < reqH; ++y)
                      memset(pDst + static_cast<size_t>(y) * pitchYUY2, 128, static_cast<size_t>(reqW) * 2);
                  }
                }
              } else {
                // Receiver offline / placeholder pattern (pitch-aware)
                if (reqSubtype == MFVideoFormat_RGB32 || reqSubtype == MFVideoFormat_ARGB32) {
                  uint8_t fillVal = static_cast<uint8_t>(20 + (frameCounter % 60));
                  for (uint32_t y = 0; y < reqH; ++y) {
                    BYTE* row = pDst + static_cast<size_t>(y) * pitchRGB;
                    for (uint32_t x = 0; x < reqW; ++x) {
                      row[x * 4 + 0] = fillVal + 40; // B
                      row[x * 4 + 1] = fillVal;      // G
                      row[x * 4 + 2] = fillVal;      // R
                      row[x * 4 + 3] = 255;          // A
                    }
                  }
                } else if (reqSubtype == MFVideoFormat_YUY2) {
                  for (uint32_t y = 0; y < reqH; ++y)
                    memset(pDst + static_cast<size_t>(y) * pitchYUY2, 128, static_cast<size_t>(reqW) * 2);
                } else {  // NV12
                  uint8_t yVal = static_cast<uint8_t>(40 + (frameCounter % 60));
                  for (uint32_t y = 0; y < reqH; ++y)
                    memset(pDst + static_cast<size_t>(y) * pitchNV12, yVal, reqW);
                  BYTE* dstUV = pDst + static_cast<size_t>(pitchNV12) * reqH;
                  for (uint32_t y = 0; y < reqH / 2; ++y)
                    memset(dstUV + static_cast<size_t>(y) * pitchNV12, 128, reqW);
                }
              }

              // Contiguous (tight) length consumers expect, independent of pitch.
              DWORD tightLen = static_cast<DWORD>(reqW) * reqH * 4;
              if (reqSubtype == MFVideoFormat_NV12) tightLen = static_cast<DWORD>(reqW) * reqH * 3 / 2;
              else if (reqSubtype == MFVideoFormat_YUY2) tightLen = static_cast<DWORD>(reqW) * reqH * 2;

              if (locked2D) {
                p2d->Unlock2D();
                DWORD contig = 0;
                if (SUCCEEDED(p2d->GetContiguousLength(&contig)) && contig > 0) tightLen = contig;
              } else {
                pBuffer->Unlock();
              }
              pBuffer->SetCurrentLength(tightLen);
            }
            if (p2d) { p2d->Release(); p2d = nullptr; }
            pSample->AddBuffer(pBuffer);
            pBuffer->Release();
          }

          pSample->SetSampleTime(sampleTimeHns);
          pSample->SetSampleDuration(frameDurationHns);
          pSample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
          if (pToken) {
            pSample->SetUnknown(MFSampleExtension_Token, pToken);
          }
          frameCounter++;

          if (pEventQueue_) {
            pEventQueue_->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, pSample);
          }

          // Throttle logging: the previous per-frame fopen/fclose produced a 240 MB
          // log and added latency to every sample. Log the first few, then ~once/10s.
          if (frameCounter <= 5 || frameCounter % 300 == 0) {
            LogMF("Stream::workerThread delivered sample #%llu, ts=%lld, dur=%llu, realFrame=%s",
                  frameCounter, sampleTimeHns, frameDurationHns, gotRealFrame ? "YES" : "NO");
          }

          pSample->Release();
        }
        if (pToken) pToken->Release();
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    if (hPaceTimer) CloseHandle(hPaceTimer);
    ipcReader.close();
    LogMF("Stream::workerThread exited");
  }

  std::atomic<ULONG> cRef_{1};
  IMFMediaSource* pSource_ = nullptr;
  IMFStreamDescriptor* pSD_ = nullptr;
  IMFMediaEventQueue* pEventQueue_ = nullptr;
  IMFAttributes* pStreamAttributes_ = nullptr;

  std::mutex mutex_;
  bool isActive_ = false;
  bool stopThread_ = false;
  MF_STREAM_STATE streamState_ = MF_STREAM_STATE_STOPPED;
  std::thread* pThread_ = nullptr;
  std::vector<IUnknown*> tokens_;

  GUID selectedSubtype_ = MFVideoFormat_NV12;
  UINT32 selectedWidth_ = 1920;
  UINT32 selectedHeight_ = 1080;
  UINT32 selectedFpsNum_ = 30;
  UINT32 selectedFpsDen_ = 1;
};

class PhoneCamVirtualMediaSource : public IMFMediaSourceEx, public IMFGetService, public IKsControl, public IMFActivate, public IKsPropertySet, public IMFRealTimeClientEx, public IMFSampleAllocatorControl {
public:
  PhoneCamVirtualMediaSource() {
    LogMF("Source::Ctor creating source object (ptr=%p)", this);
    g_cRefModule++;
    MFCreateEventQueue(&pEventQueue_);
    MFCreateAttributes(&pSourceAttributes_, 16);
    if (pSourceAttributes_) {
      pSourceAttributes_->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
      pSourceAttributes_->SetString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, L"PhoneCam Virtual Camera");
      pSourceAttributes_->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_CATEGORY, KSCATEGORY_VIDEO_CAMERA);
    }
    createDescriptors();
  }

  virtual ~PhoneCamVirtualMediaSource() {
    LogMF("Source::Dtor destroying source object (ptr=%p)", this);
    Shutdown();
    if (pSourceAttributes_) pSourceAttributes_->Release();
    if (pEventQueue_) { pEventQueue_->Shutdown(); pEventQueue_->Release(); }
    if (pPD_) pPD_->Release();
    if (pStream_) pStream_->Release();
    g_cRefModule--;
  }

  // IUnknown
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    std::string gStr = GuidToStr(riid);
    const char* name = GetIidName(riid);

    if (riid == IID_IUnknown || riid == IID_IMFMediaEventGenerator || riid == IID_IMFMediaSource) {
      *ppv = static_cast<IMFMediaSource*>(this);
      AddRef();
      return S_OK;
    } else if (riid == IID_IMFMediaSourceEx) {
      *ppv = static_cast<IMFMediaSourceEx*>(this);
      AddRef();
      return S_OK;
    } else if (riid == IID_IMFGetService) {
      *ppv = static_cast<IMFGetService*>(this);
      AddRef();
      return S_OK;
    } else if (riid == IID_IKsControl_GUID) {
      *ppv = static_cast<IKsControl*>(this);
      AddRef();
      return S_OK;
    } else if (riid == IID_IKsPropertySet_GUID) {
      *ppv = static_cast<IKsPropertySet*>(this);
      AddRef();
      return S_OK;
    } else if (riid == IID_IMFActivate) {
      *ppv = static_cast<IMFActivate*>(this);
      AddRef();
      return S_OK;
    } else if (riid == IID_IMFAttributes) {
      *ppv = static_cast<IMFAttributes*>(this);
      AddRef();
      return S_OK;
    } else if (riid == __uuidof(IMFRealTimeClientEx)) {
      *ppv = static_cast<IMFRealTimeClientEx*>(this);
      AddRef();
      return S_OK;
    } else if (riid == __uuidof(IMFSampleAllocatorControl)) {
      *ppv = static_cast<IMFSampleAllocatorControl*>(this);
      AddRef();
      return S_OK;
    }

    *ppv = nullptr;
    return E_NOINTERFACE;
  }

  // IMFSampleAllocatorControl
  // Frame Server queries this on the capture (device-proxy) path used by Windows
  // Camera / Discord / Teams to negotiate sample allocation. A plain MediaSource
  // (verifier via SourceReader) never exercises it, which is why the verifier
  // worked while real consumers failed with "no video stream". We allocate our own
  // IMFSample/2D buffers, so we declare a custom allocator and accept (ignore) any
  // allocator Frame Server offers.
  STDMETHODIMP SetDefaultAllocator(DWORD dwOutputStreamID, IUnknown* pAllocator) override {
    LogMF("Source::SetDefaultAllocator(stream=%lu, alloc=%p)", dwOutputStreamID, pAllocator);
    return S_OK;
  }
  STDMETHODIMP GetAllocatorUsage(DWORD dwOutputStreamID, DWORD* pdwInputStreamID, MFSampleAllocatorUsage* peUsage) override {
    if (pdwInputStreamID) *pdwInputStreamID = 0;
    if (peUsage) *peUsage = MFSampleAllocatorUsage_UsesCustomAllocator;
    return S_OK;
  }

  // IMFRealTimeClientEx
  STDMETHODIMP RegisterThreadsEx(DWORD* pdwTaskIndex, LPCWSTR wszClass, LONG dwBasePriority) override { return S_OK; }
  STDMETHODIMP UnregisterThreads() override { return S_OK; }
  STDMETHODIMP SetWorkQueueEx(DWORD dwWorkQueueId, LONG lWorkItemPriority) override { return S_OK; }

  // IKsPropertySet
  STDMETHODIMP Set(REFGUID guidPropSet, DWORD dwPropID, LPVOID pInstanceData, DWORD cbInstanceData, LPVOID pPropData, DWORD cbPropData) override { return HRESULT_FROM_WIN32(ERROR_NOT_FOUND); }
  STDMETHODIMP Get(REFGUID guidPropSet, DWORD dwPropID, LPVOID pInstanceData, DWORD cbInstanceData, LPVOID pPropData, DWORD cbPropData, DWORD* pcbReturnedData) override { if (pcbReturnedData) *pcbReturnedData = 0; return HRESULT_FROM_WIN32(ERROR_NOT_FOUND); }
  STDMETHODIMP QuerySupported(REFGUID guidPropSet, DWORD dwPropID, DWORD* pTypeSupport) override { if (pTypeSupport) *pTypeSupport = 0; return HRESULT_FROM_WIN32(ERROR_NOT_FOUND); }

  // IMFActivate
  STDMETHODIMP ActivateObject(REFIID riid, void** ppv) override { return QueryInterface(riid, ppv); }
  STDMETHODIMP ShutdownObject() override { return Shutdown(); }
  STDMETHODIMP DetachObject() override { return S_OK; }

  // IMFAttributes delegation
  STDMETHODIMP GetItem(REFGUID guidKey, PROPVARIANT* pValue) override { return pSourceAttributes_ ? pSourceAttributes_->GetItem(guidKey, pValue) : E_UNEXPECTED; }
  STDMETHODIMP GetItemType(REFGUID guidKey, MF_ATTRIBUTE_TYPE* pType) override { return pSourceAttributes_ ? pSourceAttributes_->GetItemType(guidKey, pType) : E_UNEXPECTED; }
  STDMETHODIMP CompareItem(REFGUID guidKey, REFPROPVARIANT Value, BOOL* pbResult) override { return pSourceAttributes_ ? pSourceAttributes_->CompareItem(guidKey, Value, pbResult) : E_UNEXPECTED; }
  STDMETHODIMP Compare(IMFAttributes* pTheirs, MF_ATTRIBUTES_MATCH_TYPE MatchType, BOOL* pbResult) override { return pSourceAttributes_ ? pSourceAttributes_->Compare(pTheirs, MatchType, pbResult) : E_UNEXPECTED; }
  STDMETHODIMP GetUINT32(REFGUID guidKey, UINT32* punValue) override { return pSourceAttributes_ ? pSourceAttributes_->GetUINT32(guidKey, punValue) : E_UNEXPECTED; }
  STDMETHODIMP GetUINT64(REFGUID guidKey, UINT64* punValue) override { return pSourceAttributes_ ? pSourceAttributes_->GetUINT64(guidKey, punValue) : E_UNEXPECTED; }
  STDMETHODIMP GetDouble(REFGUID guidKey, double* pfValue) override { return pSourceAttributes_ ? pSourceAttributes_->GetDouble(guidKey, pfValue) : E_UNEXPECTED; }
  STDMETHODIMP GetGUID(REFGUID guidKey, GUID* pguidValue) override { return pSourceAttributes_ ? pSourceAttributes_->GetGUID(guidKey, pguidValue) : E_UNEXPECTED; }
  STDMETHODIMP GetStringLength(REFGUID guidKey, UINT32* pcchLength) override { return pSourceAttributes_ ? pSourceAttributes_->GetStringLength(guidKey, pcchLength) : E_UNEXPECTED; }
  STDMETHODIMP GetString(REFGUID guidKey, LPWSTR pwszValue, UINT32 cchBufSize, UINT32* pcchLength) override { return pSourceAttributes_ ? pSourceAttributes_->GetString(guidKey, pwszValue, cchBufSize, pcchLength) : E_UNEXPECTED; }
  STDMETHODIMP GetAllocatedString(REFGUID guidKey, LPWSTR* ppwszValue, UINT32* pcchLength) override { return pSourceAttributes_ ? pSourceAttributes_->GetAllocatedString(guidKey, ppwszValue, pcchLength) : E_UNEXPECTED; }
  STDMETHODIMP GetBlobSize(REFGUID guidKey, UINT32* pcbBlobSize) override { return pSourceAttributes_ ? pSourceAttributes_->GetBlobSize(guidKey, pcbBlobSize) : E_UNEXPECTED; }
  STDMETHODIMP GetBlob(REFGUID guidKey, UINT8* pBuf, UINT32 cbBufSize, UINT32* pcbBlobSize) override { return pSourceAttributes_ ? pSourceAttributes_->GetBlob(guidKey, pBuf, cbBufSize, pcbBlobSize) : E_UNEXPECTED; }
  STDMETHODIMP GetAllocatedBlob(REFGUID guidKey, UINT8** ppBuf, UINT32* pcbSize) override { return pSourceAttributes_ ? pSourceAttributes_->GetAllocatedBlob(guidKey, ppBuf, pcbSize) : E_UNEXPECTED; }
  STDMETHODIMP GetUnknown(REFGUID guidKey, REFIID riid, LPVOID* ppv) override { return pSourceAttributes_ ? pSourceAttributes_->GetUnknown(guidKey, riid, ppv) : E_UNEXPECTED; }
  STDMETHODIMP SetItem(REFGUID guidKey, REFPROPVARIANT Value) override { return pSourceAttributes_ ? pSourceAttributes_->SetItem(guidKey, Value) : E_UNEXPECTED; }
  STDMETHODIMP DeleteItem(REFGUID guidKey) override { return pSourceAttributes_ ? pSourceAttributes_->DeleteItem(guidKey) : E_UNEXPECTED; }
  STDMETHODIMP DeleteAllItems() override { return pSourceAttributes_ ? pSourceAttributes_->DeleteAllItems() : E_UNEXPECTED; }
  STDMETHODIMP SetUINT32(REFGUID guidKey, UINT32 unValue) override { return pSourceAttributes_ ? pSourceAttributes_->SetUINT32(guidKey, unValue) : E_UNEXPECTED; }
  STDMETHODIMP SetUINT64(REFGUID guidKey, UINT64 unValue) override { return pSourceAttributes_ ? pSourceAttributes_->SetUINT64(guidKey, unValue) : E_UNEXPECTED; }
  STDMETHODIMP SetDouble(REFGUID guidKey, double fValue) override { return pSourceAttributes_ ? pSourceAttributes_->SetDouble(guidKey, fValue) : E_UNEXPECTED; }
  STDMETHODIMP SetGUID(REFGUID guidKey, REFGUID guidValue) override { return pSourceAttributes_ ? pSourceAttributes_->SetGUID(guidKey, guidValue) : E_UNEXPECTED; }
  STDMETHODIMP SetString(REFGUID guidKey, LPCWSTR wszValue) override { return pSourceAttributes_ ? pSourceAttributes_->SetString(guidKey, wszValue) : E_UNEXPECTED; }
  STDMETHODIMP SetBlob(REFGUID guidKey, const UINT8* pBuf, UINT32 cbBufSize) override { return pSourceAttributes_ ? pSourceAttributes_->SetBlob(guidKey, pBuf, cbBufSize) : E_UNEXPECTED; }
  STDMETHODIMP SetUnknown(REFGUID guidKey, IUnknown* pUnknown) override { return pSourceAttributes_ ? pSourceAttributes_->SetUnknown(guidKey, pUnknown) : E_UNEXPECTED; }
  STDMETHODIMP LockStore() override { return pSourceAttributes_ ? pSourceAttributes_->LockStore() : E_UNEXPECTED; }
  STDMETHODIMP UnlockStore() override { return pSourceAttributes_ ? pSourceAttributes_->UnlockStore() : E_UNEXPECTED; }
  STDMETHODIMP GetCount(UINT32* pcItems) override { return pSourceAttributes_ ? pSourceAttributes_->GetCount(pcItems) : E_UNEXPECTED; }
  STDMETHODIMP GetItemByIndex(UINT32 unIndex, GUID* pguidKey, PROPVARIANT* pValue) override { return pSourceAttributes_ ? pSourceAttributes_->GetItemByIndex(unIndex, pguidKey, pValue) : E_UNEXPECTED; }
  STDMETHODIMP CopyAllItems(IMFAttributes* pDest) override { return pSourceAttributes_ ? pSourceAttributes_->CopyAllItems(pDest) : E_UNEXPECTED; }

  STDMETHODIMP_(ULONG) AddRef() override { return ++cRef_; }
  STDMETHODIMP_(ULONG) Release() override {
    ULONG ref = --cRef_;
    if (ref == 0) delete this;
    return ref;
  }

  // IMFMediaEventGenerator
  STDMETHODIMP GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) override {
    return pEventQueue_ ? pEventQueue_->GetEvent(dwFlags, ppEvent) : E_UNEXPECTED;
  }
  STDMETHODIMP BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) override {
    return pEventQueue_ ? pEventQueue_->BeginGetEvent(pCallback, punkState) : E_UNEXPECTED;
  }
  STDMETHODIMP EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) override {
    return pEventQueue_ ? pEventQueue_->EndGetEvent(pResult, ppEvent) : E_UNEXPECTED;
  }
  STDMETHODIMP QueueEvent(MediaEventType met, REFGUID guidExtendedType, HRESULT hrStatus, const PROPVARIANT* pvValue) override {
    return pEventQueue_ ? pEventQueue_->QueueEventParamVar(met, guidExtendedType, hrStatus, pvValue) : E_UNEXPECTED;
  }

  // IMFMediaSource
  STDMETHODIMP GetCharacteristics(DWORD* pdwCharacteristics) override {
    if (!pdwCharacteristics) return E_POINTER;
    *pdwCharacteristics = MFMEDIASOURCE_IS_LIVE;
    return S_OK;
  }

  STDMETHODIMP CreatePresentationDescriptor(IMFPresentationDescriptor** ppPresentationDescriptor) override {
    if (!ppPresentationDescriptor) return E_POINTER;
    if (!pPD_) return E_UNEXPECTED;
    return pPD_->Clone(ppPresentationDescriptor);
  }

  STDMETHODIMP Start(IMFPresentationDescriptor* pPD, const GUID* pguidTimeFormat, const PROPVARIANT* pvarStartPosition) override {
    LogMF("Source::Start");
    PROPVARIANT var;
    PropVariantInit(&var);
    if (pvarStartPosition) {
      PropVariantCopy(&var, pvarStartPosition);
    }

    if (pStream_) {
      if (pEventQueue_) {
        PROPVARIANT varStream;
        PropVariantInit(&varStream);
        varStream.vt = VT_UNKNOWN;
        varStream.punkVal = static_cast<IMFMediaStream*>(pStream_);
        varStream.punkVal->AddRef();

        IMFMediaEvent* pEvent = nullptr;
        if (SUCCEEDED(MFCreateMediaEvent(MENewStream, GUID_NULL, S_OK, &varStream, &pEvent))) {
          if (pPD) {
            pEvent->SetUnknown(MF_EVENT_START_PRESENTATION_DESCRIPTOR_GUID, pPD);
          }
          pEventQueue_->QueueEvent(pEvent);
          pEvent->Release();
        } else {
          pEventQueue_->QueueEventParamVar(MENewStream, GUID_NULL, S_OK, &varStream);
        }
        PropVariantClear(&varStream);
      }
      pStream_->startStream(pvarStartPosition);
    }

    if (pEventQueue_) {
      pEventQueue_->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &var);
    }
    PropVariantClear(&var);
    return S_OK;
  }

  STDMETHODIMP Stop() override {
    LogMF("Source::Stop");
    if (pStream_) {
      pStream_->stopStream();
    }
    if (pEventQueue_) {
      PROPVARIANT var;
      PropVariantInit(&var);
      pEventQueue_->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, &var);
    }
    return S_OK;
  }

  STDMETHODIMP Pause() override {
    return MF_E_INVALID_STATE_TRANSITION;
  }

  STDMETHODIMP Shutdown() override {
    LogMF("Source::Shutdown");
    if (pStream_) pStream_->stopThread();
    return S_OK;
  }

  // IMFMediaSourceEx
  STDMETHODIMP GetSourceAttributes(IMFAttributes** ppAttributes) override {
    if (!ppAttributes) return E_POINTER;
    if (!pSourceAttributes_) return E_UNEXPECTED;
    *ppAttributes = pSourceAttributes_;
    (*ppAttributes)->AddRef();
    return S_OK;
  }

  STDMETHODIMP GetStreamAttributes(DWORD dwStreamIdentifier, IMFAttributes** ppAttributes) override {
    if (!ppAttributes) return E_POINTER;
    if (dwStreamIdentifier != 0 || !pStream_) return E_INVALIDARG;
    *ppAttributes = pStream_->getStreamAttributes();
    return *ppAttributes ? S_OK : E_FAIL;
  }

  STDMETHODIMP SetD3DManager(IUnknown* pManager) override {
    LogMF("Source::SetD3DManager(ptr=%p)", pManager);
    return S_OK;
  }

  // IMFGetService
  STDMETHODIMP GetService(REFGUID guidService, REFIID riid, LPVOID* ppvObject) override {
    if (!ppvObject) return E_POINTER;
    if (guidService == MF_MEDIASOURCE_SERVICE || guidService == GUID_NULL) {
      return QueryInterface(riid, ppvObject);
    }
    *ppvObject = nullptr;
    return MF_E_UNSUPPORTED_SERVICE;
  }

  // IKsControl
  STDMETHODIMP KsProperty(PKSPROPERTY Property, ULONG PropertyLength, LPVOID PropertyData, ULONG DataLength, ULONG* BytesReturned) override {
    if (BytesReturned) *BytesReturned = 0;
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
  }

  STDMETHODIMP KsMethod(PKSMETHOD Method, ULONG MethodLength, LPVOID MethodData, ULONG DataLength, ULONG* BytesReturned) override {
    if (BytesReturned) *BytesReturned = 0;
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
  }

  STDMETHODIMP KsEvent(PKSEVENT Event, ULONG EventLength, LPVOID EventData, ULONG DataLength, ULONG* BytesReturned) override {
    if (BytesReturned) *BytesReturned = 0;
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
  }

private:
  IMFMediaType* createMediaType(REFGUID subtype, UINT32 width, UINT32 height, UINT32 fpsNum, UINT32 fpsDen) {
    IMFMediaType* pMT = nullptr;
    MFCreateMediaType(&pMT);
    pMT->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    pMT->SetGUID(MF_MT_SUBTYPE, subtype);
    MFSetAttributeSize(pMT, MF_MT_FRAME_SIZE, width, height);
    MFSetAttributeRatio(pMT, MF_MT_FRAME_RATE, fpsNum, fpsDen);
    MFSetAttributeRatio(pMT, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    pMT->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    pMT->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    pMT->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);

    DWORD sampleSize = (subtype == MFVideoFormat_RGB32 || subtype == MFVideoFormat_ARGB32) ? (width * height * 4)
                      : ((subtype == MFVideoFormat_YUY2) ? (width * height * 2) : (width * height * 3 / 2));
    pMT->SetUINT32(MF_MT_SAMPLE_SIZE, sampleSize);
    pMT->SetUINT32(MF_MT_DEFAULT_STRIDE, (subtype == MFVideoFormat_RGB32 || subtype == MFVideoFormat_ARGB32) ? (width * 4) : ((subtype == MFVideoFormat_YUY2) ? (width * 2) : width));
    return pMT;
  }

  void createDescriptors() {
    std::vector<IMFMediaType*> mediaTypes;

    // 1. NV12 3840x2160 @ 30 FPS (4K30)
    mediaTypes.push_back(createMediaType(MFVideoFormat_NV12, 3840, 2160, 30, 1));
    // 2. NV12 1920x1080 @ 60 FPS (1080p60)
    mediaTypes.push_back(createMediaType(MFVideoFormat_NV12, 1920, 1080, 60, 1));
    // 3. NV12 1920x1080 @ 30 FPS (1080p30)
    mediaTypes.push_back(createMediaType(MFVideoFormat_NV12, 1920, 1080, 30, 1));
    // 4. NV12 1280x720 @ 30 FPS (720p30)
    mediaTypes.push_back(createMediaType(MFVideoFormat_NV12, 1280, 720, 30, 1));
    // 5. YUY2 1280x720 @ 30 FPS (720p30)
    mediaTypes.push_back(createMediaType(MFVideoFormat_YUY2, 1280, 720, 30, 1));
    // 6. RGB32 1920x1080 @ 30 FPS (RGB32 Fallback)
    mediaTypes.push_back(createMediaType(MFVideoFormat_RGB32, 1920, 1080, 30, 1));

    IMFStreamDescriptor* pSD = nullptr;
    MFCreateStreamDescriptor(0, static_cast<DWORD>(mediaTypes.size()), mediaTypes.data(), &pSD);

    if (pSD) {
      IMFMediaTypeHandler* pHandler = nullptr;
      if (SUCCEEDED(pSD->GetMediaTypeHandler(&pHandler))) {
        pHandler->SetCurrentMediaType(mediaTypes[1]); // Default 1080p60 NV12
        pHandler->Release();
      }
    }

    pStream_ = new PhoneCamVirtualMediaStream(this, pSD);
    if (pStream_) {
      pStream_->setCurrentMediaType(mediaTypes[1]);
    }

    for (auto* mt : mediaTypes) {
      mt->Release();
    }

    if (pSD) {
      pSD->SetUINT32(MF_DEVICESTREAM_STREAM_ID, 0);
      pSD->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, 1);
      pSD->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, PIN_CATEGORY_CAPTURE_GUID);
      pSD->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color);
      pSD->SetUINT32(MF_SD_VIDEO_MAX_INITIAL_BITRATE_GUID, 1920 * 1080 * 12 * 30);
    }

    IMFStreamDescriptor* pSDArray[] = { pSD };
    MFCreatePresentationDescriptor(1, pSDArray, &pPD_);
    // CRITICAL: MFCreatePresentationDescriptor leaves all streams DESELECTED.
    // SourceReader force-selects streams so the verifier worked, but Frame Server's
    // device proxy (used by Windows Camera, Discord, Teams, ...) reads the source's
    // DEFAULT selection, sees no selected video stream, and fails activation with
    // MF_E_... 0xC00DABE7 "capture source does not have a video stream" BEFORE ever
    // calling Start(). Select stream 0 so real consumers see a live video stream.
    if (pPD_) {
      HRESULT hrSel = pPD_->SelectStream(0);
      LogMF("Source::createDescriptors SelectStream(0) hr=0x%08lx", static_cast<unsigned long>(hrSel));
    }
    if (pSD) pSD->Release();

    // Publish a sensor profile collection. Windows Camera / MediaCapture
    // (MediaFrameSourceGroup) require this to recognize the device as a usable
    // camera; without it real consumers fail with 0xC00DABE7 "no video stream"
    // even though SourceReader (verifier) works. Legacy profile covers <=30 fps,
    // HighFrameRate covers >=60 fps; filters accept any resolution/subtype.
    if (pSourceAttributes_) {
      IMFSensorProfileCollection* pProfileCollection = nullptr;
      if (SUCCEEDED(MFCreateSensorProfileCollection(&pProfileCollection)) && pProfileCollection) {
        IMFSensorProfile* pProfile = nullptr;
        if (SUCCEEDED(MFCreateSensorProfile(KSCAMERAPROFILE_Legacy, 0, nullptr, &pProfile)) && pProfile) {
          pProfile->AddProfileFilter(0, L"((RES==;FRT<=30,1;SUT==))");
          pProfileCollection->AddProfile(pProfile);
          pProfile->Release();
          pProfile = nullptr;
        }
        if (SUCCEEDED(MFCreateSensorProfile(KSCAMERAPROFILE_HighFrameRate, 0, nullptr, &pProfile)) && pProfile) {
          pProfile->AddProfileFilter(0, L"((RES==;FRT>=60,1;SUT==))");
          pProfileCollection->AddProfile(pProfile);
          pProfile->Release();
          pProfile = nullptr;
        }
        HRESULT hrProf = pSourceAttributes_->SetUnknown(MF_DEVICEMFT_SENSORPROFILE_COLLECTION, pProfileCollection);
        LogMF("Source::createDescriptors set SENSORPROFILE_COLLECTION hr=0x%08lx", static_cast<unsigned long>(hrProf));
        pProfileCollection->Release();
      }
    }
  }

  std::atomic<ULONG> cRef_{1};
  IMFMediaEventQueue* pEventQueue_ = nullptr;
  IMFPresentationDescriptor* pPD_ = nullptr;
  IMFAttributes* pSourceAttributes_ = nullptr;
  PhoneCamVirtualMediaStream* pStream_ = nullptr;
};

class ClassFactory : public IClassFactory {
public:
  // IUnknown
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IClassFactory) {
      *ppv = static_cast<IClassFactory*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }

  STDMETHODIMP_(ULONG) AddRef() override { return ++cRef_; }
  STDMETHODIMP_(ULONG) Release() override {
    ULONG ref = --cRef_;
    if (ref == 0) delete this;
    return ref;
  }

  // IClassFactory
  STDMETHODIMP CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) override {
    if (pUnkOuter) return CLASS_E_NOAGGREGATION;
    PhoneCamVirtualMediaSource* pSource = new PhoneCamVirtualMediaSource();
    HRESULT hr = pSource->QueryInterface(riid, ppv);
    pSource->Release();
    return hr;
  }

  STDMETHODIMP LockServer(BOOL fLock) override {
    if (fLock) g_cRefModule++;
    else g_cRefModule--;
    return S_OK;
  }

private:
  std::atomic<ULONG> cRef_{1};
};

} // namespace phonecam

#pragma comment(linker, "/EXPORT:DllGetClassObject,PRIVATE")
#pragma comment(linker, "/EXPORT:DllCanUnloadNow,PRIVATE")
#pragma comment(linker, "/EXPORT:DllRegisterServer,PRIVATE")
#pragma comment(linker, "/EXPORT:DllUnregisterServer,PRIVATE")

STDAPI DllCanUnloadNow() {
  return g_cRefModule == 0 ? S_OK : S_FALSE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
  if (rclsid != CLSID_PhoneCamVirtualCameraSource) return CLASS_E_CLASSNOTAVAILABLE;
  phonecam::ClassFactory* pFactory = new phonecam::ClassFactory();
  HRESULT hr = pFactory->QueryInterface(riid, ppv);
  pFactory->Release();
  return hr;
}

STDAPI DllRegisterServer() {
  wchar_t szModule[MAX_PATH] = {0};
  GetModuleFileNameW(g_hModule, szModule, MAX_PATH);

  auto registerInHive = [szModule](HKEY hRootKey) {
    HKEY hClsidKey = nullptr;
    LONG lRes = RegCreateKeyExW(hRootKey, L"Software\\Classes\\CLSID", 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &hClsidKey, nullptr);
    if (lRes == ERROR_SUCCESS) {
      HKEY hGuidKey = nullptr;
      lRes = RegCreateKeyExW(hClsidKey, kClsidString, 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &hGuidKey, nullptr);
      RegCloseKey(hClsidKey);
      if (lRes == ERROR_SUCCESS) {
        RegSetValueExW(hGuidKey, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(kFriendlyName), static_cast<DWORD>((wcslen(kFriendlyName) + 1) * sizeof(wchar_t)));
        HKEY hInprocKey = nullptr;
        lRes = RegCreateKeyExW(hGuidKey, L"InprocServer32", 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &hInprocKey, nullptr);
        if (lRes == ERROR_SUCCESS) {
          RegSetValueExW(hInprocKey, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(szModule), static_cast<DWORD>((wcslen(szModule) + 1) * sizeof(wchar_t)));
          const wchar_t* szThreading = L"Both";
          RegSetValueExW(hInprocKey, L"ThreadingModel", 0, REG_SZ, reinterpret_cast<const BYTE*>(szThreading), static_cast<DWORD>((wcslen(szThreading) + 1) * sizeof(wchar_t)));
          RegCloseKey(hInprocKey);
        }
        RegCloseKey(hGuidKey);
      }
    }

    std::wstring msPath = L"Software\\Microsoft\\Windows Media Foundation\\MediaSources\\" + std::wstring(kClsidString);
    HKEY hMsKey = nullptr;
    if (RegCreateKeyExW(hRootKey, msPath.c_str(), 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &hMsKey, nullptr) == ERROR_SUCCESS) {
      RegSetValueExW(hMsKey, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(kFriendlyName), static_cast<DWORD>((wcslen(kFriendlyName) + 1) * sizeof(wchar_t)));
      RegCloseKey(hMsKey);
    }
  };

  registerInHive(HKEY_CURRENT_USER);
  registerInHive(HKEY_LOCAL_MACHINE);
  return S_OK;
}

STDAPI DllUnregisterServer() {
  wchar_t szKey[256];
  swprintf_s(szKey, L"Software\\Classes\\CLSID\\%s", kClsidString);
  RegDeleteTreeW(HKEY_CURRENT_USER, szKey);
  RegDeleteTreeW(HKEY_LOCAL_MACHINE, szKey);

  swprintf_s(szKey, L"Software\\Microsoft\\Windows Media Foundation\\MediaSources\\%s", kClsidString);
  RegDeleteTreeW(HKEY_CURRENT_USER, szKey);
  RegDeleteTreeW(HKEY_LOCAL_MACHINE, szKey);
  return S_OK;
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
  if (fdwReason == DLL_PROCESS_ATTACH) {
    g_hModule = hinstDLL;
    DisableThreadLibraryCalls(hinstDLL);
    LogMF("DLL_PROCESS_ATTACH loaded into host process");
  } else if (fdwReason == DLL_PROCESS_DETACH) {
    LogMF("DLL_PROCESS_DETACH unloaded from host process");
  }
  return TRUE;
}

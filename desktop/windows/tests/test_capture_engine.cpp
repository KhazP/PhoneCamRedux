// test_capture_engine.cpp
//
// Reproduces how REAL apps (Windows Camera, Discord, Teams) open a camera: via the
// Media Foundation capture pipeline (IMFCaptureEngine / DevProxy), NOT via
// MFCreateSourceReaderFromMediaSource (which is what our verifier uses and why it
// passed while real consumers failed with 0xC00DABE7 "no video stream").
//
// Enumerates the PhoneCam virtual camera, initializes the capture engine on it,
// starts preview with a sample callback, and reports the exact HRESULT + how many
// frames actually arrived. Runs in the interactive session (no admin needed).

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfcaptureengine.h>
#include <mferror.h>
#include <atomic>
#include <cstdio>
#include <string>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

static HANDLE g_initDone = nullptr;
static HANDLE g_previewStarted = nullptr;
static std::atomic<HRESULT> g_lastError{S_OK};
static std::atomic<uint32_t> g_sampleCount{0};

static std::string hrStr(HRESULT hr) {
  char b[32];
  snprintf(b, sizeof(b), "0x%08lX", static_cast<unsigned long>(hr));
  return b;
}

class EventCb : public IMFCaptureEngineOnEventCallback {
  std::atomic<ULONG> ref_{1};
public:
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (riid == IID_IUnknown || riid == __uuidof(IMFCaptureEngineOnEventCallback)) {
      *ppv = static_cast<IMFCaptureEngineOnEventCallback*>(this); AddRef(); return S_OK;
    }
    *ppv = nullptr; return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++ref_; }
  STDMETHODIMP_(ULONG) Release() override { ULONG r = --ref_; if (!r) delete this; return r; }
  STDMETHODIMP OnEvent(IMFMediaEvent* pEvent) override {
    GUID ext = GUID_NULL; HRESULT st = S_OK;
    pEvent->GetExtendedType(&ext);
    pEvent->GetStatus(&st);
    if (FAILED(st)) g_lastError = st;
    if (ext == MF_CAPTURE_ENGINE_INITIALIZED) {
      printf("[event] INITIALIZED status=%s\n", hrStr(st).c_str());
      SetEvent(g_initDone);
    } else if (ext == MF_CAPTURE_ENGINE_PREVIEW_STARTED) {
      printf("[event] PREVIEW_STARTED status=%s\n", hrStr(st).c_str());
      SetEvent(g_previewStarted);
    } else if (ext == MF_CAPTURE_ENGINE_ERROR) {
      printf("[event] ENGINE_ERROR status=%s\n", hrStr(st).c_str());
      SetEvent(g_initDone); SetEvent(g_previewStarted);
    } else {
      wchar_t g[64]; StringFromGUID2(ext, g, 64);
      wprintf(L"[event] other=%s status=0x%08lX\n", g, (unsigned long)st);
    }
    return S_OK;
  }
};

class SampleCb : public IMFCaptureEngineOnSampleCallback {
  std::atomic<ULONG> ref_{1};
public:
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (riid == IID_IUnknown || riid == __uuidof(IMFCaptureEngineOnSampleCallback)) {
      *ppv = static_cast<IMFCaptureEngineOnSampleCallback*>(this); AddRef(); return S_OK;
    }
    *ppv = nullptr; return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++ref_; }
  STDMETHODIMP_(ULONG) Release() override { ULONG r = --ref_; if (!r) delete this; return r; }
  STDMETHODIMP OnSample(IMFSample* pSample) override {
    if (pSample) {
      uint32_t n = ++g_sampleCount;
      if (n <= 5 || n % 30 == 0) {
        LONGLONG t = 0; pSample->GetSampleTime(&t);
        DWORD len = 0; pSample->GetTotalLength(&len);
        printf("[sample] #%u ts=%lld len=%lu\n", n, t, len);
      }
    }
    return S_OK;
  }
};

int main() {
  g_initDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  g_previewStarted = CreateEventW(nullptr, TRUE, FALSE, nullptr);

  HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
  if (FAILED(hr)) { printf("MFStartup failed %s\n", hrStr(hr).c_str()); return 2; }

  // Enumerate video capture devices; pick the PhoneCam one.
  IMFAttributes* pAttr = nullptr; MFCreateAttributes(&pAttr, 1);
  pAttr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
  IMFActivate** ppDev = nullptr; UINT32 count = 0;
  hr = MFEnumDeviceSources(pAttr, &ppDev, &count);
  pAttr->Release();
  if (FAILED(hr) || count == 0) { printf("no devices %s\n", hrStr(hr).c_str()); return 3; }

  IMFActivate* pCam = nullptr;
  for (UINT32 i = 0; i < count; ++i) {
    WCHAR* name = nullptr; UINT32 nl = 0;
    if (SUCCEEDED(ppDev[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &nl)) && name) {
      std::wstring wn(name);
      if (wn.find(L"PhoneCam") != std::wstring::npos && !pCam) { pCam = ppDev[i]; pCam->AddRef(); }
      wprintf(L"  device[%u]: %s\n", i, name);
      CoTaskMemFree(name);
    }
  }
  for (UINT32 i = 0; i < count; ++i) ppDev[i]->Release();
  CoTaskMemFree(ppDev);
  if (!pCam) { printf("PhoneCam not found\n"); return 4; }

  // Create capture engine.
  IMFCaptureEngineClassFactory* pFactory = nullptr;
  hr = CoCreateInstance(CLSID_MFCaptureEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pFactory));
  if (FAILED(hr)) { printf("class factory failed %s\n", hrStr(hr).c_str()); return 5; }

  IMFCaptureEngine* pEngine = nullptr;
  hr = pFactory->CreateInstance(CLSID_MFCaptureEngine, IID_PPV_ARGS(&pEngine));
  pFactory->Release();
  if (FAILED(hr)) { printf("create engine failed %s\n", hrStr(hr).c_str()); return 6; }

  EventCb* pEventCb = new EventCb();
  hr = pEngine->Initialize(pEventCb, nullptr, nullptr, pCam);
  printf("Initialize() returned %s\n", hrStr(hr).c_str());
  if (FAILED(hr)) { printf("REPRODUCED failure at Initialize: %s\n", hrStr(hr).c_str()); return 10; }

  WaitForSingleObject(g_initDone, 15000);
  if (FAILED(g_lastError.load())) {
    printf("REPRODUCED failure (init event): %s\n", hrStr(g_lastError.load()).c_str());
    return 11;
  }

  // Set up preview sink with a sample callback on the source's native type.
  IMFCaptureSink* pSink = nullptr;
  hr = pEngine->GetSink(MF_CAPTURE_ENGINE_SINK_TYPE_PREVIEW, &pSink);
  if (FAILED(hr)) { printf("GetSink failed %s\n", hrStr(hr).c_str()); return 12; }
  IMFCapturePreviewSink* pPreview = nullptr;
  hr = pSink->QueryInterface(IID_PPV_ARGS(&pPreview));
  if (FAILED(hr)) { printf("QI preview sink failed %s\n", hrStr(hr).c_str()); return 13; }

  IMFCaptureSource* pSource = nullptr;
  hr = pEngine->GetSource(&pSource);
  if (FAILED(hr)) { printf("GetSource failed %s\n", hrStr(hr).c_str()); return 14; }

  // Report how many device streams the capture source exposes + each category/type.
  DWORD devStreamCount = 0;
  pSource->GetDeviceStreamCount(&devStreamCount);
  printf("device stream count = %lu\n", devStreamCount);
  for (DWORD i = 0; i < devStreamCount; ++i) {
    MF_CAPTURE_ENGINE_STREAM_CATEGORY cat = MF_CAPTURE_ENGINE_STREAM_CATEGORY_VIDEO_PREVIEW;
    pSource->GetDeviceStreamCategory(i, &cat);
    IMFMediaType* mt = nullptr;
    GUID sub = GUID_NULL; UINT32 w = 0, h = 0;
    if (SUCCEEDED(pSource->GetCurrentDeviceMediaType(i, &mt)) && mt) {
      mt->GetGUID(MF_MT_SUBTYPE, &sub);
      MFGetAttributeSize(mt, MF_MT_FRAME_SIZE, &w, &h);
      mt->Release();
    }
    wchar_t sg[64]; StringFromGUID2(sub, sg, 64);
    // category: 0=preview 1=capture 2=photo-indep 3=photo-dep 4=audio 5=unsupported 6=metadata
    wprintf(L"  stream[%lu] category=%d  type=%ux%u subtype=%s\n", i, (int)cat, w, h, sg);
  }

  const DWORD kStream = 0;  // first (only) video stream
  IMFMediaType* pType = nullptr;
  hr = pSource->GetCurrentDeviceMediaType(kStream, &pType);
  printf("GetCurrentDeviceMediaType(0) %s\n", hrStr(hr).c_str());

  DWORD sinkStreamIndex = 0;
  if (SUCCEEDED(hr) && pType) {
    hr = pPreview->AddStream(kStream, pType, nullptr, &sinkStreamIndex);
    printf("AddStream %s (sinkIndex=%lu)\n", hrStr(hr).c_str(), sinkStreamIndex);
    pType->Release();
  }
  if (FAILED(hr)) { printf("REPRODUCED failure at AddStream/type: %s\n", hrStr(hr).c_str()); return 15; }

  SampleCb* pSampleCb = new SampleCb();
  hr = pPreview->SetSampleCallback(sinkStreamIndex, pSampleCb);
  printf("SetSampleCallback %s\n", hrStr(hr).c_str());

  hr = pEngine->StartPreview();
  printf("StartPreview() returned %s\n", hrStr(hr).c_str());
  if (FAILED(hr)) { printf("REPRODUCED failure at StartPreview: %s\n", hrStr(hr).c_str()); return 16; }

  WaitForSingleObject(g_previewStarted, 15000);
  if (FAILED(g_lastError.load())) {
    printf("REPRODUCED failure (preview event): %s\n", hrStr(g_lastError.load()).c_str());
    return 17;
  }

  // Collect frames for 5 seconds.
  Sleep(5000);
  uint32_t got = g_sampleCount.load();
  printf("\n=== RESULT: %u frames received via capture engine ===\n", got);

  pEngine->StopPreview();
  if (pSource) pSource->Release();
  if (pPreview) pPreview->Release();
  if (pSink) pSink->Release();
  pEngine->Release();
  pCam->Release();
  MFShutdown();
  CoUninitialize();
  return got > 0 ? 0 : 20;
}

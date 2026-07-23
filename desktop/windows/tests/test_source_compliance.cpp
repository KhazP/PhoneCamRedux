#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <iostream>
#include <cassert>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

static const GUID CLSID_PhoneCamVirtualCameraSource = 
{ 0x1bf2f2f1, 0x5c41, 0x4c0b, { 0xb5, 0x3b, 0xb6, 0x06, 0x62, 0x7b, 0x60, 0xf3 } };

// KS PINNAME_VIDEO_CAPTURE (NOT DirectShow PIN_CATEGORY_CAPTURE) — see mf_source_dll.cpp.
static const GUID PIN_CATEGORY_CAPTURE_GUID =
{ 0xfb6c4281, 0x0353, 0x11d1, { 0x90, 0x5f, 0x00, 0x00, 0xc0, 0xcc, 0x16, 0xba } };

static const GUID IID_IKsControl_GUID = 
{ 0x28f470d2, 0xb2b2, 0x11d1, { 0xa5, 0x64, 0x00, 0x00, 0xf8, 0x75, 0x4d, 0xa1 } };

int main() {
  std::cout << "[Test Source Compliance] Starting Frame Server compliance audit on phonecam-mf-source.dll...\n";

  HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
    std::cerr << "[Test Error] CoInitializeEx failed: 0x" << std::hex << hr << "\n";
    return 1;
  }

  hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
  if (FAILED(hr)) {
    std::cerr << "[Test Error] MFStartup failed: 0x" << std::hex << hr << "\n";
    CoUninitialize();
    return 2;
  }

  HMODULE hDll = LoadLibraryW(L"phonecam-mf-source.dll");
  if (!hDll) {
    std::cerr << "[Test Error] Failed to load phonecam-mf-source.dll. Win32 Error: " << GetLastError() << "\n";
    MFShutdown();
    CoUninitialize();
    return 3;
  }

  typedef HRESULT(STDAPICALLTYPE* PfnDllGetClassObject)(REFCLSID, REFIID, void**);
  PfnDllGetClassObject pfnGetClassObject = (PfnDllGetClassObject)GetProcAddress(hDll, "DllGetClassObject");
  if (!pfnGetClassObject) {
    std::cerr << "[Test Error] DllGetClassObject export not found!\n";
    FreeLibrary(hDll);
    MFShutdown();
    CoUninitialize();
    return 4;
  }

  IClassFactory* pFactory = nullptr;
  hr = pfnGetClassObject(CLSID_PhoneCamVirtualCameraSource, IID_PPV_ARGS(&pFactory));
  if (FAILED(hr) || !pFactory) {
    std::cerr << "[Test Error] DllGetClassObject failed: 0x" << std::hex << hr << "\n";
    FreeLibrary(hDll);
    MFShutdown();
    CoUninitialize();
    return 5;
  }

  IMFMediaSource* pSource = nullptr;
  hr = pFactory->CreateInstance(nullptr, IID_PPV_ARGS(&pSource));
  pFactory->Release();
  if (FAILED(hr) || !pSource) {
    std::cerr << "[Test Error] CreateInstance failed: 0x" << std::hex << hr << "\n";
    FreeLibrary(hDll);
    MFShutdown();
    CoUninitialize();
    return 6;
  }

  std::cout << "  [1/8] Verifying IUnknown... ";
  IUnknown* pUnk = nullptr;
  if (SUCCEEDED(pSource->QueryInterface(IID_PPV_ARGS(&pUnk)))) {
    std::cout << "OK\n";
    pUnk->Release();
  } else { std::cout << "FAIL\n"; return 10; }

  std::cout << "  [2/8] Verifying IMFMediaEventGenerator... ";
  IMFMediaEventGenerator* pEvt = nullptr;
  if (SUCCEEDED(pSource->QueryInterface(IID_PPV_ARGS(&pEvt)))) {
    std::cout << "OK\n";
    pEvt->Release();
  } else { std::cout << "FAIL\n"; return 11; }

  std::cout << "  [3/8] Verifying IMFMediaSource... ";
  IMFMediaSource* pSrcCheck = nullptr;
  if (SUCCEEDED(pSource->QueryInterface(IID_PPV_ARGS(&pSrcCheck)))) {
    std::cout << "OK\n";
    pSrcCheck->Release();
  } else { std::cout << "FAIL\n"; return 12; }

  std::cout << "  [4/8] Verifying IMFMediaSourceEx... ";
  IMFMediaSourceEx* pSourceEx = nullptr;
  if (SUCCEEDED(pSource->QueryInterface(IID_PPV_ARGS(&pSourceEx)))) {
    std::cout << "OK\n";
  } else { std::cout << "FAIL\n"; return 13; }

  std::cout << "  [5/8] Verifying IMFGetService... ";
  IMFGetService* pGetService = nullptr;
  if (SUCCEEDED(pSource->QueryInterface(IID_PPV_ARGS(&pGetService)))) {
    std::cout << "OK\n";
    pGetService->Release();
  } else { std::cout << "FAIL\n"; return 14; }

  std::cout << "  [6/8] Verifying IKsControl... ";
  IUnknown* pKsControl = nullptr;
  if (SUCCEEDED(pSource->QueryInterface(IID_IKsControl_GUID, (void**)&pKsControl))) {
    std::cout << "OK\n";
    pKsControl->Release();
  } else { std::cout << "FAIL\n"; return 15; }

  std::cout << "  [7/8] Verifying Stream Descriptors & Mandatory Attributes... ";
  IMFPresentationDescriptor* pPD = nullptr;
  hr = pSource->CreatePresentationDescriptor(&pPD);
  if (FAILED(hr) || !pPD) {
    std::cout << "FAIL (CreatePresentationDescriptor: 0x" << std::hex << hr << ")\n";
    pSourceEx->Release();
    pSource->Release();
    FreeLibrary(hDll);
    MFShutdown();
    CoUninitialize();
    return 16;
  }

  BOOL fSelected = FALSE;
  IMFStreamDescriptor* pSD = nullptr;
  hr = pPD->GetStreamDescriptorByIndex(0, &fSelected, &pSD);
  if (FAILED(hr) || !pSD) {
    std::cout << "FAIL (GetStreamDescriptorByIndex: 0x" << std::hex << hr << ")\n";
    pPD->Release();
    pSourceEx->Release();
    pSource->Release();
    FreeLibrary(hDll);
    MFShutdown();
    CoUninitialize();
    return 17;
  }

  UINT32 streamId = 999;
  GUID category = GUID_NULL;
  UINT32 frameTypes = 0;
  pSD->GetUINT32(MF_DEVICESTREAM_STREAM_ID, &streamId);
  pSD->GetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, &category);
  pSD->GetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, &frameTypes);

  // fSelected MUST be TRUE: Frame Server's device proxy (Windows Camera, Discord,
  // Teams) reads the default stream selection and fails with "no video stream"
  // (0xC00DABE7) if the video stream is not selected in the presentation descriptor.
  if (streamId != 0 || category != PIN_CATEGORY_CAPTURE_GUID || frameTypes == 0 || !fSelected) {
    std::cout << "FAIL (Stream ID: " << streamId << ", Category match: " << (category == PIN_CATEGORY_CAPTURE_GUID)
              << ", Selected: " << (fSelected ? "YES" : "NO") << ")\n";
    pSD->Release();
    pPD->Release();
    pSourceEx->Release();
    pSource->Release();
    FreeLibrary(hDll);
    MFShutdown();
    CoUninitialize();
    return 18;
  }
  std::cout << "OK (Stream ID: 0, Category: PIN_CATEGORY_CAPTURE, Types: 0x" << std::hex << frameTypes << std::dec << ")\n";
  pSD->Release();
  pPD->Release();

  std::cout << "  [8/8] Verifying Pause() returning invalid-state result... ";
  HRESULT hrPause = pSource->Pause();
  if (hrPause == ((HRESULT)0xC00D36B2L) || hrPause == ((HRESULT)0xC00D3E82L)) { // MF_E_INVALID_STATE_TRANSITION or MF_E_INVALIDREQUEST
    std::cout << "OK (0x" << std::hex << hrPause << ")\n";
  } else {
    std::cout << "FAIL (Returned: 0x" << std::hex << hrPause << ")\n";
    pSourceEx->Release();
    pSource->Release();
    FreeLibrary(hDll);
    MFShutdown();
    CoUninitialize();
    return 19;
  }

  std::cout << "  [9/9] Testing IMFSourceReader sample reading directly from IMFMediaSource... ";
  IMFSourceReader* pReader = nullptr;
  HRESULT hrReader = MFCreateSourceReaderFromMediaSource(pSource, nullptr, &pReader);
  if (FAILED(hrReader) || !pReader) {
    std::cout << "FAIL (MFCreateSourceReaderFromMediaSource: 0x" << std::hex << hrReader << ")\n";
    pSourceEx->Release();
    pSource->Release();
    FreeLibrary(hDll);
    MFShutdown();
    CoUninitialize();
    return 20;
  }

  pReader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);

  // Real assertion: require exactly kRequested non-null samples, each with a valid
  // (monotonic, non-negative) timestamp and a non-zero buffer length. The previous
  // version printed a hardcoded "Read 30/30" and only checked FAILED(hr), so it
  // passed even when every ReadSample returned S_OK with a NULL sample (0 frames).
  const uint32_t kRequested = 30;
  uint32_t attempts = 0;
  uint32_t successfulReads = 0;
  uint32_t nullSamples = 0;
  uint32_t streamTicks = 0;
  uint32_t errors = 0;
  uint32_t emptyBuffers = 0;
  uint32_t nonMonotonic = 0;
  LONGLONG lastTs = -1;

  while (successfulReads < kRequested && attempts < kRequested * 20) {
    attempts++;
    DWORD actualStreamIndex = 0;
    DWORD streamFlags = 0;
    LONGLONG timestamp = 0;
    IMFSample* pSample = nullptr;

    HRESULT hrSample = pReader->ReadSample(
        MF_SOURCE_READER_FIRST_VIDEO_STREAM,
        0,
        &actualStreamIndex,
        &streamFlags,
        &timestamp,
        &pSample);

    if (FAILED(hrSample)) {
      errors++;
      if (pSample) { pSample->Release(); }
      continue;
    }
    if (streamFlags & MF_SOURCE_READERF_STREAMTICK) {
      streamTicks++;
    }
    if (!pSample) {
      nullSamples++;
      Sleep(5);
      continue;
    }

    // Validate the sample payload.
    DWORD totalLen = 0;
    if (SUCCEEDED(pSample->GetTotalLength(&totalLen)) && totalLen == 0) {
      emptyBuffers++;
    }
    if (timestamp < 0 || (lastTs >= 0 && timestamp <= lastTs)) {
      nonMonotonic++;
    }
    lastTs = timestamp;

    successfulReads++;
    pSample->Release();
  }

  pReader->Release();

  std::cout << "\n      [read attempts]     " << std::dec << attempts << "\n"
            << "      [successful reads]  " << successfulReads << "\n"
            << "      [null samples]      " << nullSamples << "\n"
            << "      [stream ticks]      " << streamTicks << "\n"
            << "      [errors]            " << errors << "\n"
            << "      [empty buffers]     " << emptyBuffers << "\n"
            << "      [non-monotonic]     " << nonMonotonic << "\n";

  if (successfulReads < kRequested || errors > 0 || emptyBuffers > 0 || nonMonotonic > 0) {
    std::cout << "  [9/9] FAIL (received " << successfulReads << "/" << kRequested
              << " valid samples; errors=" << errors << ", empty=" << emptyBuffers
              << ", non-monotonic=" << nonMonotonic << ")\n";
    pSourceEx->Release();
    pSource->Release();
    FreeLibrary(hDll);
    MFShutdown();
    CoUninitialize();
    return 21;
  }

  std::cout << "  [9/9] OK (Read " << successfulReads << "/" << kRequested
            << " valid non-null samples with monotonic timestamps and non-zero buffers)\n";

  pSourceEx->Release();
  pSource->Release();

  FreeLibrary(hDll);
  MFShutdown();
  CoUninitialize();

  std::cout << "\n[COMPLIANCE PASS] All Media Foundation Virtual Camera Source compliance audits PASSED!\n";
  return 0;
}

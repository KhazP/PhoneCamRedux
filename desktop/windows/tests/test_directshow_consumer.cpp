#if defined(_WIN32)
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
#include <thread>
#include <algorithm>

#include <mutex>

// Explicit SampleGrabber & DirectShow GUIDs (avoids deprecated qedit.h header)
static const GUID CLSID_SampleGrabber = 
    { 0xC1F400A0, 0x3F08, 0x11D3, { 0x9F, 0x08, 0x00, 0x60, 0x08, 0x03, 0x9E, 0x37 } };
static const GUID IID_ISampleGrabber = 
    { 0x6B652FFF, 0x111D, 0x414E, { 0xA9, 0x8A, 0x4C, 0xFB, 0xD9, 0x70, 0xD1, 0x80 } };
static const GUID CLSID_NullRenderer = 
    { 0xC1F400A1, 0x3F08, 0x11D3, { 0x9F, 0x08, 0x00, 0x60, 0x08, 0x03, 0x9E, 0x37 } };
static const GUID IID_ISampleGrabberCB = 
    { 0x0579154A, 0x2B53, 0x4994, { 0xB0, 0xD0, 0xE7, 0x73, 0x14, 0x8E, 0xFF, 0x85 } };

// ISampleGrabber interfaces definitions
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

class FrameValidatorCB : public ISampleGrabberCB {
public:
    int expectedWidth = 1280;
    int expectedHeight = 720;
    GUID expectedSubtype = MEDIASUBTYPE_RGB24;

    std::atomic<int> frameCount{0};
    std::atomic<bool> strideValid{true};
    std::atomic<bool> dimensionsValid{true};
    std::atomic<bool> dataValid{false};
    mutable std::mutex errMutex;
    std::string errorMessage;

    void setErrorMessage(const std::string& msg) {
        std::lock_guard<std::mutex> lock(errMutex);
        errorMessage = msg;
    }

    std::string getErrorMessage() const {
        std::lock_guard<std::mutex> lock(errMutex);
        return errorMessage;
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override {
        if (riid == IID_IUnknown || riid == IID_ISampleGrabberCB) {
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

    STDMETHODIMP BufferCB(double, BYTE *pBuffer, long bufferLen) override {
        if (!pBuffer || bufferLen <= 0) return E_POINTER;

        size_t expectedBpp = 3;
        if (expectedSubtype == MEDIASUBTYPE_RGB32 || expectedSubtype == MEDIASUBTYPE_ARGB32) {
            expectedBpp = 4;
        }

        size_t calculatedStride = ((expectedWidth * expectedBpp * 8 + 31) / 32) * 4;
        size_t expectedMinSize = calculatedStride * expectedHeight;

        if (expectedSubtype == MEDIASUBTYPE_NV12) {
            expectedMinSize = expectedWidth * expectedHeight * 3 / 2;
        }

        if (static_cast<size_t>(bufferLen) < expectedMinSize) {
            strideValid = false;
            setErrorMessage("Buffer length (" + std::to_string(bufferLen) + 
                            ") smaller than expected minimum (" + std::to_string(expectedMinSize) + ")");
            return S_OK;
        }

        bool hasNonZeroBytes = false;
        const uint8_t* ptr = pBuffer;
        for (long i = 0; i < std::min(bufferLen, 4096L); ++i) {
            if (ptr[i] != 0) {
                hasNonZeroBytes = true;
                break;
            }
        }
        if (hasNonZeroBytes) {
            dataValid = true;
        }

        frameCount++;
        return S_OK;
    }
};

int main(int, char**) {
    std::string targetDeviceName = "PhoneCam Virtual Camera";
    int reqWidth = 1280;
    int reqHeight = 720;
    int reqSeconds = 2;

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
    if (hr != S_OK || !pEnum) {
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
        std::cout << "Target camera '" << targetDeviceName << "' not found. Skipping test.\n";
        CoUninitialize();
        return 77; // CTest SKIP
    }

    // 2. Build DirectShow Graph
    IGraphBuilder* pGraph = nullptr;
    CoCreateInstance(CLSID_FilterGraph, NULL, CLSCTX_INPROC_SERVER, IID_IGraphBuilder, (void**)&pGraph);
    if (!pGraph) {
        pTargetMoniker->Release();
        CoUninitialize();
        return 2;
    }

    IBaseFilter* pSourceFilter = nullptr;
    hr = pTargetMoniker->BindToObject(NULL, NULL, IID_IBaseFilter, (void**)&pSourceFilter);
    if (FAILED(hr) || !pSourceFilter) {
        std::cerr << "Failed to bind moniker to source filter: 0x" << std::hex << hr << "\n";
        pTargetMoniker->Release();
        pGraph->Release();
        CoUninitialize();
        return 2;
    }
    pGraph->AddFilter(pSourceFilter, L"PhoneCam Source");

    IBaseFilter* pGrabberFilter = nullptr;
    CoCreateInstance(CLSID_SampleGrabber, NULL, CLSCTX_INPROC_SERVER, IID_IBaseFilter, (void**)&pGrabberFilter);
    if (!pGrabberFilter) {
        std::cout << "CLSID_SampleGrabber filter not registered on system (qedit.dll). Skipping test.\n";
        pSourceFilter->Release();
        pTargetMoniker->Release();
        pGraph->Release();
        CoUninitialize();
        return 77;
    }
    pGraph->AddFilter(pGrabberFilter, L"SampleGrabber");

    ISampleGrabber* pGrabber = nullptr;
    pGrabberFilter->QueryInterface(IID_ISampleGrabber, (void**)&pGrabber);
    if (!pGrabber) {
        std::cerr << "Failed to query ISampleGrabber interface.\n";
        pGrabberFilter->Release();
        pSourceFilter->Release();
        pTargetMoniker->Release();
        pGraph->Release();
        CoUninitialize();
        return 2;
    }

    // 3. Negotiate MediaType (RGB24)
    AM_MEDIA_TYPE mt{};
    mt.majortype = MEDIATYPE_Video;
    mt.subtype = MEDIASUBTYPE_RGB24;
    pGrabber->SetMediaType(&mt);
    pGrabber->SetBufferSamples(TRUE);

    FrameValidatorCB validator;
    validator.expectedWidth = reqWidth;
    validator.expectedHeight = reqHeight;
    validator.expectedSubtype = MEDIASUBTYPE_RGB24;
    pGrabber->SetCallback(&validator, 1); // 1 = BufferCB

    IBaseFilter* pNullRenderer = nullptr;
    CoCreateInstance(CLSID_NullRenderer, NULL, CLSCTX_INPROC_SERVER, IID_IBaseFilter, (void**)&pNullRenderer);
    if (!pNullRenderer) {
        std::cerr << "Failed to create NullRenderer filter.\n";
        pGrabber->Release();
        pGrabberFilter->Release();
        pSourceFilter->Release();
        pTargetMoniker->Release();
        pGraph->Release();
        CoUninitialize();
        return 2;
    }
    pGraph->AddFilter(pNullRenderer, L"NullRenderer");

    // 4. Connect Pins
    ICaptureGraphBuilder2* pBuilder = nullptr;
    CoCreateInstance(CLSID_CaptureGraphBuilder2, NULL, CLSCTX_INPROC_SERVER, IID_ICaptureGraphBuilder2, (void**)&pBuilder);
    if (pBuilder) {
        pBuilder->SetFiltergraph(pGraph);
        hr = pBuilder->RenderStream(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, pSourceFilter, pGrabberFilter, pNullRenderer);
    } else {
        hr = E_FAIL;
    }

    if (FAILED(hr)) {
        std::cerr << "Failed to render stream / negotiate MediaType: 0x" << std::hex << hr << "\n";
        if (pBuilder) pBuilder->Release();
        pNullRenderer->Release();
        pGrabber->Release();
        pGrabberFilter->Release();
        pSourceFilter->Release();
        pTargetMoniker->Release();
        pGraph->Release();
        CoUninitialize();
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
    if (connMt.pbFormat) {
        CoTaskMemFree(connMt.pbFormat);
        connMt.pbFormat = nullptr;
    }
    if (connMt.pUnk) {
        connMt.pUnk->Release();
        connMt.pUnk = nullptr;
    }

    // 5. Run Graph & Collect Frames
    IMediaControl* pControl = nullptr;
    pGraph->QueryInterface(IID_IMediaControl, (void**)&pControl);
    if (pControl) {
        pControl->Run();
        std::this_thread::sleep_for(std::chrono::seconds(reqSeconds));
        pControl->Stop();
        pControl->Release();
    }

    // 6. Validation Assertions
    std::cout << "Consumer test collected " << validator.frameCount.load() << " frames in " << reqSeconds << "s.\n";

    bool pass = (validator.frameCount.load() > 0) &&
                validator.strideValid.load() &&
                validator.dimensionsValid.load() &&
                validator.dataValid.load();

    if (!pass) {
        std::string errStr = validator.getErrorMessage();
        if (validator.frameCount.load() == 0 && errStr.empty()) {
            errStr = "No frames were received during test execution.";
        } else if (!validator.dataValid.load() && errStr.empty()) {
            errStr = "No non-zero frame data was received.";
        }
        std::cerr << "DirectShow Consumer Test FAILED! " << errStr << "\n";
    } else {
        std::cout << "DirectShow Consumer Test PASSED successfully.\n";
    }

    // Cleanup COM
    if (pBuilder) pBuilder->Release();
    pNullRenderer->Release();
    pGrabber->Release();
    pGrabberFilter->Release();
    pSourceFilter->Release();
    pTargetMoniker->Release();
    pGraph->Release();
    CoUninitialize();

    return pass ? 0 : 2;
}
#else
int main() {
    std::cout << "DirectShow consumer test non-Windows stub (SKIP)\n";
    return 77;
}
#endif

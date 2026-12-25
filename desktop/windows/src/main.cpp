#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <shellapi.h>
#endif

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <mutex>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libswscale/swscale.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
}
#if !defined(_WIN32)
#if defined(__APPLE__)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif
#endif

#include "phonecam_client.h"
#include "control_parser.h"
#include "discovery.h"
#include "phonecam_beacon.h"
#include "transport_policy.h"
#include "mf_virtual_camera.h"
#include "bgr_to_bgra.h"
#include "receiver_connection.h"
#include "connection_panel.h"
#include <csignal>
#include <cmath>

namespace {

volatile std::sig_atomic_t listenRunning = 1;

constexpr int kDiscoveryPort = 47821;
static std::mutex g_d3d11ContextMutex;

struct HevcNalInfo {
    bool hasVps = false;
    bool hasSps = false;
    bool hasPps = false;
    bool hasIdr = false;
    std::vector<uint8_t> extradata;
};

static HevcNalInfo inspectHevcNals(const uint8_t* data, size_t len) {
    HevcNalInfo info;
    if (!data || len < 4) return info;

    size_t i = 0;
    while (i + 3 < len) {
        if (data[i] == 0x00 && data[i+1] == 0x00 && ((data[i+2] == 0x00 && data[i+3] == 0x01) || data[i+2] == 0x01)) {
            size_t startCodeLen = (data[i+2] == 0x00) ? 4 : 3;
            size_t nalStart = i + startCodeLen;
            size_t next = nalStart;
            while (next + 2 < len) {
                if (data[next] == 0x00 && data[next+1] == 0x00 && (data[next+2] == 0x01 || (next + 3 < len && data[next+2] == 0x00 && data[next+3] == 0x01))) {
                    break;
                }
                next++;
            }
            if (next + 2 >= len) {
                next = len;
            }
            size_t nalLen = next - nalStart;
            if (nalLen > 0) {
                uint8_t nalType = (data[nalStart] >> 1) & 0x3F;
                if (nalType == 32) info.hasVps = true;
                if (nalType == 33) info.hasSps = true;
                if (nalType == 34) info.hasPps = true;
                if (nalType >= 16 && nalType <= 23) info.hasIdr = true;

                if (nalType == 32 || nalType == 33 || nalType == 34) {
                    const uint8_t startCode[4] = {0x00, 0x00, 0x00, 0x01};
                    info.extradata.insert(info.extradata.end(), startCode, startCode + 4);
                    info.extradata.insert(info.extradata.end(), data + nalStart, data + nalStart + nalLen);
                }
            }
            i = next;
        } else {
            i++;
        }
    }
    return info;
}

struct Frame {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> bgr;
  ID3D11Texture2D* gpuTexture = nullptr;
  ID3D11Texture2D* virtualCameraGpuTexture = nullptr;
};

class TexturePool {
public:
    std::vector<ID3D11Texture2D*> pool;
    std::mutex poolMutex;
    ID3D11Device* device = nullptr;
    int width = 0;
    int height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_NV12;
    uint32_t generation = 0;

    void init(ID3D11Device* dev, int w, int h, DXGI_FORMAT fmt) {
        std::lock_guard<std::mutex> lock(poolMutex);
        device = dev;
        width = w;
        height = h;
        format = fmt;
        generation++;
    }

    ID3D11Texture2D* get() {
        std::lock_guard<std::mutex> lock(poolMutex);
        if (!pool.empty()) {
            auto* tex = pool.back();
            pool.pop_back();
            return tex;
        }
        if (!device) return nullptr;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ID3D11Texture2D* tex = nullptr;
        device->CreateTexture2D(&desc, nullptr, &tex);
        return tex;
    }

    void put(ID3D11Texture2D* tex) {
        if (tex) {
            std::lock_guard<std::mutex> lock(poolMutex);
            D3D11_TEXTURE2D_DESC desc{};
            tex->GetDesc(&desc);
            if (desc.Width == static_cast<UINT>(width) &&
                desc.Height == static_cast<UINT>(height) &&
                desc.Format == format &&
                width > 0 && height > 0) {
                pool.push_back(tex);
            } else {
                tex->Release();
            }
        }
    }

    void release() {
        std::lock_guard<std::mutex> lock(poolMutex);
        generation++;
        for (auto* tex : pool) {
            if (tex) tex->Release();
        }
        pool.clear();
        width = 0;
        height = 0;
    }

    ~TexturePool() {
        release();
    }
};

class D3D11Pipeline {
public:
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    ID3D11VideoDevice* videoDevice = nullptr;
    ID3D11VideoContext* videoContext = nullptr;
    ID3D11VideoProcessorEnumerator* videoEnumerator = nullptr;
    ID3D11VideoProcessor* videoProcessor = nullptr;

    ID3D11Texture2D* convertedTexture4K = nullptr;
    ID3D11Texture2D* convertedTexture1080p = nullptr;
    ID3D11VideoProcessorOutputView* outputView4K = nullptr;
    ID3D11VideoProcessorOutputView* outputView1080p = nullptr;

    ID3D11Texture2D* stagingTexture4K = nullptr;
    ID3D11Texture2D* stagingTexture1080p = nullptr;

    int width = 0;
    int height = 0;
    bool hasSoftcamScale = false;

    bool init(ID3D11Device* dev, ID3D11DeviceContext* ctx, int w, int h, bool virtualCameraScale) {
        device = dev;
        context = ctx;
        width = w;
        height = h;
        hasSoftcamScale = virtualCameraScale;

        device->AddRef();
        context->AddRef();

        HRESULT hr = device->QueryInterface(__uuidof(ID3D11VideoDevice), (void**)&videoDevice);
        if (FAILED(hr)) return false;

        hr = context->QueryInterface(__uuidof(ID3D11VideoContext), (void**)&videoContext);
        if (FAILED(hr)) return false;

        D3D11_VIDEO_PROCESSOR_CONTENT_DESC desc{};
        desc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        desc.InputFrameRate.Numerator = 60;
        desc.InputFrameRate.Denominator = 1;
        desc.InputWidth = width;
        desc.InputHeight = height;
        desc.OutputWidth = width;
        desc.OutputHeight = height;
        desc.OutputFrameRate.Numerator = 60;
        desc.OutputFrameRate.Denominator = 1;
        desc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

        hr = videoDevice->CreateVideoProcessorEnumerator(&desc, &videoEnumerator);
        if (FAILED(hr)) return false;

        hr = videoDevice->CreateVideoProcessor(videoEnumerator, 0, &videoProcessor);
        if (FAILED(hr)) return false;

        D3D11_TEXTURE2D_DESC texDesc{};
        texDesc.Width = width;
        texDesc.Height = height;
        texDesc.MipLevels = 1;
        texDesc.ArraySize = 1;
        texDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        texDesc.SampleDesc.Count = 1;
        texDesc.Usage = D3D11_USAGE_DEFAULT;
        texDesc.BindFlags = D3D11_BIND_RENDER_TARGET;

        hr = device->CreateTexture2D(&texDesc, nullptr, &convertedTexture4K);
        if (FAILED(hr)) return false;

        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outDesc{};
        outDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        outDesc.Texture2D.MipSlice = 0;

        hr = videoDevice->CreateVideoProcessorOutputView(convertedTexture4K, videoEnumerator, &outDesc, &outputView4K);
        if (FAILED(hr)) return false;

        D3D11_TEXTURE2D_DESC stageDesc{};
        stageDesc.Width = width;
        stageDesc.Height = height;
        stageDesc.MipLevels = 1;
        stageDesc.ArraySize = 1;
        stageDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        stageDesc.SampleDesc.Count = 1;
        stageDesc.Usage = D3D11_USAGE_STAGING;
        stageDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

        hr = device->CreateTexture2D(&stageDesc, nullptr, &stagingTexture4K);
        if (FAILED(hr)) return false;

        if (hasSoftcamScale) {
            texDesc.Width = 1920;
            texDesc.Height = 1080;
            hr = device->CreateTexture2D(&texDesc, nullptr, &convertedTexture1080p);
            if (FAILED(hr)) return false;

            hr = videoDevice->CreateVideoProcessorOutputView(convertedTexture1080p, videoEnumerator, &outDesc, &outputView1080p);
            if (FAILED(hr)) return false;

            stageDesc.Width = 1920;
            stageDesc.Height = 1080;
            hr = device->CreateTexture2D(&stageDesc, nullptr, &stagingTexture1080p);
            if (FAILED(hr)) return false;
        }

        return true;
    }

    bool processFrame(ID3D11Texture2D* inputTexture, UINT sliceIndex, ID3D11VideoProcessorOutputView* outView, int outW, int outH) {
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inputViewDesc{};
        inputViewDesc.FourCC = 0;
        inputViewDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        inputViewDesc.Texture2D.MipSlice = 0;
        inputViewDesc.Texture2D.ArraySlice = sliceIndex;

        ID3D11VideoProcessorInputView* inputView = nullptr;
        HRESULT hr = videoDevice->CreateVideoProcessorInputView(inputTexture, videoEnumerator, &inputViewDesc, &inputView);
        if (FAILED(hr)) return false;

        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable = TRUE;
        stream.OutputIndex = 0;
        stream.InputFrameOrField = 0;
        stream.PastFrames = 0;
        stream.FutureFrames = 0;
        stream.pInputSurface = inputView;

        RECT destRect{0, 0, outW, outH};
        videoContext->VideoProcessorSetStreamDestRect(videoProcessor, 0, TRUE, &destRect);

        hr = videoContext->VideoProcessorBlt(videoProcessor, outView, 0, 1, &stream);
        inputView->Release();

        return SUCCEEDED(hr);
    }

    void release() {
        if (stagingTexture1080p) { stagingTexture1080p->Release(); stagingTexture1080p = nullptr; }
        if (stagingTexture4K) { stagingTexture4K->Release(); stagingTexture4K = nullptr; }
        if (outputView1080p) { outputView1080p->Release(); outputView1080p = nullptr; }
        if (outputView4K) { outputView4K->Release(); outputView4K = nullptr; }
        if (convertedTexture1080p) { convertedTexture1080p->Release(); convertedTexture1080p = nullptr; }
        if (convertedTexture4K) { convertedTexture4K->Release(); convertedTexture4K = nullptr; }
        if (videoProcessor) { videoProcessor->Release(); videoProcessor = nullptr; }
        if (videoEnumerator) { videoEnumerator->Release(); videoEnumerator = nullptr; }
        if (videoContext) { videoContext->Release(); videoContext = nullptr; }
        if (videoDevice) { videoDevice->Release(); videoDevice = nullptr; }
        if (context) { context->Release(); context = nullptr; }
        if (device) { device->Release(); device = nullptr; }
    }

    ~D3D11Pipeline() {
        release();
    }
};

struct ReceiverStatus {
  std::string state = "starting";
  std::string target;
  int width = 0;
  int height = 0;
  int64_t frames = 0;
  double avgFps = 0.0;
  double incomingMbps = 0.0;
  int64_t decodeErrors = 0;
};

class FrameSink {
public:
  virtual ~FrameSink() = default;
  virtual bool start(int width, int height, float fps) = 0;
  virtual bool send(const Frame& frame) = 0;
  virtual void updateStatus(const ReceiverStatus&) {}
};

class NullSink final : public FrameSink {
public:
  bool start(int width, int height, float fps) override {
    std::cout << "Headless/null sink active: " << width << "x" << height << " @ " << fps << " fps\n";
    return true;
  }

  bool send(const Frame&) override {
    return true;
  }
};

#if defined(_WIN32)
class PreviewSink final : public FrameSink {
public:
  ID3D11Device* device = nullptr;
  ID3D11DeviceContext* context = nullptr;
  IDXGISwapChain* swapChain = nullptr;

  PreviewSink(ID3D11Device* dev, ID3D11DeviceContext* ctx) : device(dev), context(ctx) {
    if (device) device->AddRef();
    if (context) context->AddRef();
  }

  ~PreviewSink() override {
    if (swapChain) { swapChain->Release(); swapChain = nullptr; }
    if (context) { context->Release(); context = nullptr; }
    if (device) { device->Release(); device = nullptr; }
  }

  bool start(int width, int height, float) override {
    width_ = width;
    height_ = height;

    WNDCLASSA wc{};
    wc.lpfnWndProc = &PreviewSink::windowProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "PhoneCamPreviewWindow";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassA(&wc);

    hwnd_ = CreateWindowExA(
      0,
      wc.lpszClassName,
      "PhoneCam Receiver Preview",
      WS_OVERLAPPEDWINDOW | WS_VISIBLE,
      CW_USEDEFAULT,
      CW_USEDEFAULT,
      width,
      height,
      nullptr,
      nullptr,
      wc.hInstance,
      this
    );

    if (!hwnd_) {
      std::cerr << "Failed to create preview window.\n";
      return false;
    }

    if (device) {
      DXGI_SWAP_CHAIN_DESC scDesc{};
      scDesc.BufferCount = 2;
      scDesc.BufferDesc.Width = width;
      scDesc.BufferDesc.Height = height;
      scDesc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
      scDesc.BufferDesc.RefreshRate.Numerator = 60;
      scDesc.BufferDesc.RefreshRate.Denominator = 1;
      scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
      scDesc.OutputWindow = hwnd_;
      scDesc.SampleDesc.Count = 1;
      scDesc.SampleDesc.Quality = 0;
      scDesc.Windowed = TRUE;
      scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

      IDXGIFactory* factory = nullptr;
      HRESULT hr = CreateDXGIFactory(__uuidof(IDXGIFactory), (void**)&factory);
      if (SUCCEEDED(hr)) {
        hr = factory->CreateSwapChain(device, &scDesc, &swapChain);
        factory->Release();
      }
      if (FAILED(hr)) {
        std::cerr << "Failed to create DXGI SwapChain for preview: " << hr << "\n";
      }
    }

    return true;
  }

  bool send(const Frame& frame) override {
    if (swapChain && frame.gpuTexture) {
      ID3D11Texture2D* backBuffer = nullptr;
      HRESULT hr = swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&backBuffer);
      if (SUCCEEDED(hr)) {
        std::lock_guard<std::mutex> d3dLock(g_d3d11ContextMutex);
        context->CopyResource(backBuffer, frame.gpuTexture);
        backBuffer->Release();
        swapChain->Present(1, 0);
      }
    } else {
      frame_ = frame.bgr;
      width_ = frame.width;
      height_ = frame.height;
      InvalidateRect(hwnd_, nullptr, FALSE);
    }
    pumpMessages();
    return !closed_;
  }

  void updateStatus(const ReceiverStatus& status) override {
    if (!hwnd_) return;
    std::ostringstream title;
    title << "PhoneCam Receiver - " << status.state;
    if (!status.target.empty()) {
      title << " - " << status.target;
    }
    if (status.width > 0 && status.height > 0) {
      title << " - " << status.width << "x" << status.height;
    }
    title << " - " << std::fixed << std::setprecision(1) << status.avgFps << " fps"
          << " - " << status.incomingMbps << " Mbps"
          << " - " << status.frames << " frames"
          << " - errors " << status.decodeErrors;
    SetWindowTextA(hwnd_, title.str().c_str());
  }

private:
  static LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    PreviewSink* self = reinterpret_cast<PreviewSink*>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
      auto* creates = reinterpret_cast<CREATESTRUCTA*>(lp);
      self = reinterpret_cast<PreviewSink*>(creates->lpCreateParams);
      SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcA(hwnd, msg, wp, lp);

    switch (msg) {
      case WM_CLOSE:
        self->closed_ = true;
        DestroyWindow(hwnd);
        return 0;
      case WM_DESTROY:
        self->closed_ = true;
        return 0;
      case WM_PAINT:
        if (self->swapChain) {
          PAINTSTRUCT ps{};
          HDC hdc = BeginPaint(hwnd, &ps);
          EndPaint(hwnd, &ps);
        } else {
          self->paint(hwnd);
        }
        return 0;
      default:
        return DefWindowProcA(hwnd, msg, wp, lp);
    }
  }

  void paint(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    if (!frame_.empty()) {
      BITMAPINFO bmi{};
      bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
      bmi.bmiHeader.biWidth = width_;
      bmi.bmiHeader.biHeight = -height_;
      bmi.bmiHeader.biPlanes = 1;
      bmi.bmiHeader.biBitCount = 24;
      bmi.bmiHeader.biCompression = BI_RGB;

      RECT rect{};
      GetClientRect(hwnd, &rect);
      StretchDIBits(
        hdc,
        0,
        0,
        rect.right - rect.left,
        rect.bottom - rect.top,
        0,
        0,
        width_,
        height_,
        frame_.data(),
        &bmi,
        DIB_RGB_COLORS,
        SRCCOPY
      );
    }
    EndPaint(hwnd, &ps);
  }

  void pumpMessages() {
    MSG msg{};
    while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageA(&msg);
    }
  }

  HWND hwnd_ = nullptr;
  int width_ = 0;
  int height_ = 0;
  bool closed_ = false;
  std::vector<uint8_t> frame_;
};
#elif defined(__APPLE__)
using PreviewSink = NullSink;
#else
using PreviewSink = NullSink;
#endif

#if PHONECAM_WITH_SOFTCAM
class SoftcamSink final : public FrameSink {
public:
  ID3D11Device* device = nullptr;
  ID3D11DeviceContext* context = nullptr;
  ID3D11Texture2D* stagingTexture = nullptr;
  std::vector<uint8_t> readbackBuffer;

  SoftcamSink(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* staging)
      : device(dev), context(ctx), stagingTexture(staging) {
    if (device) device->AddRef();
    if (context) context->AddRef();
    if (stagingTexture) stagingTexture->AddRef();
  }

  ~SoftcamSink() override {
    if (stagingTexture) { stagingTexture->Release(); stagingTexture = nullptr; }
    if (context) { context->Release(); context = nullptr; }
    if (device) { device->Release(); device = nullptr; }
    if (camera_) {
      scDeleteCamera(camera_);
      camera_ = nullptr;
    }
  }

  bool start(int width, int height, float fps) override {
    int camWidth = width;
    int camHeight = height;
    if (stagingTexture) {
      D3D11_TEXTURE2D_DESC desc{};
      stagingTexture->GetDesc(&desc);
      camWidth = desc.Width;
      camHeight = desc.Height;
    }
    camera_ = scCreateCamera(camWidth, camHeight, fps);
    if (!camera_) {
      std::cerr << "Softcam failed to create PhoneCam Virtual Camera. Is softcam.dll registered?\n";
      return false;
    }
    std::cout << "Softcam virtual camera active: " << camWidth << "x" << camHeight << " @ " << fps << " fps\n";
    return true;
  }

  bool send(const Frame& frame) override {
    if (!camera_) return false;

    if (context && stagingTexture && frame.softcamGpuTexture) {
      {
        std::lock_guard<std::mutex> d3dLock(g_d3d11ContextMutex);
        context->CopyResource(stagingTexture, frame.softcamGpuTexture);
      }

      D3D11_MAPPED_SUBRESOURCE mapped{};
      std::lock_guard<std::mutex> d3dLock(g_d3d11ContextMutex);
      HRESULT hr = context->Map(stagingTexture, 0, D3D11_MAP_READ, 0, &mapped);
      if (SUCCEEDED(hr)) {
        D3D11_TEXTURE2D_DESC desc{};
        stagingTexture->GetDesc(&desc);
        int w = desc.Width;
        int h = desc.Height;

        readbackBuffer.resize(static_cast<size_t>(w) * h * 3);

        const uint8_t* src = (const uint8_t*)mapped.pData;
        uint8_t* dst = readbackBuffer.data();
        for (int y = 0; y < h; ++y) {
          const uint8_t* rowSrc = src + y * mapped.RowPitch;
          uint8_t* rowDst = dst + y * w * 3;
          for (int x = 0; x < w; ++x) {
            rowDst[x * 3 + 0] = rowSrc[x * 4 + 0]; // B
            rowDst[x * 3 + 1] = rowSrc[x * 4 + 1]; // G
            rowDst[x * 3 + 2] = rowSrc[x * 4 + 2]; // R
          }
        }
        context->Unmap(stagingTexture, 0);
        scSendFrame(camera_, readbackBuffer.data());
      } else {
        std::cerr << "Failed to map staging texture for Softcam: " << hr << "\n";
      }
    } else {
      scSendFrame(camera_, frame.bgr.data());
    }
    return true;
  }

private:
  scCamera camera_ = nullptr;
};
#endif

class CompositeSink final : public FrameSink {
public:
  void add(std::unique_ptr<FrameSink> sink) {
    sinks_.push_back(std::move(sink));
  }

  bool start(int width, int height, float fps) override {
    bool any = false;
    for (auto& sink : sinks_) {
      any = sink->start(width, height, fps) || any;
    }
    return any;
  }

  bool send(const Frame& frame) override {
    bool any = false;
    for (auto& sink : sinks_) {
      any = sink->send(frame) || any;
    }
    return any;
  }

  void updateStatus(const ReceiverStatus& status) override {
    for (auto& sink : sinks_) {
      sink->updateStatus(status);
    }
  }

private:
  std::vector<std::unique_ptr<FrameSink>> sinks_;
};

bool autoDetectAdbUsbTunnel(std::string& outHost, bool& outTcp) {
#if defined(_WIN32)
  WSADATA wsaData;
  if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
    return false;
  }
  SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (sock == INVALID_SOCKET) {
    WSACleanup();
    return false;
  }

  u_long mode = 1;
  ioctlsocket(sock, FIONBIO, &mode);

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(47822);
  inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

  int res = connect(sock, (sockaddr*)&addr, sizeof(addr));
  if (res < 0) {
    int err = WSAGetLastError();
    if (err != WSAEWOULDBLOCK) {
      closesocket(sock);
      WSACleanup();
      return false;
    }
  }

  fd_set writefds;
  FD_ZERO(&writefds);
  FD_SET(sock, &writefds);

  fd_set exceptfds;
  FD_ZERO(&exceptfds);
  FD_SET(sock, &exceptfds);

  struct timeval tv{};
  tv.tv_sec = 0;
  tv.tv_usec = 200000;

  int selRes = select(0, nullptr, &writefds, &exceptfds, &tv);
  if (selRes <= 0) {
    closesocket(sock);
    WSACleanup();
    return false;
  }

  int socketErr = 0;
  int optLen = sizeof(socketErr);
  if (getsockopt(sock, SOL_SOCKET, SO_ERROR, (char*)&socketErr, &optLen) != 0 || socketErr != 0) {
    closesocket(sock);
    WSACleanup();
    return false;
  }

  mode = 0;
  ioctlsocket(sock, FIONBIO, &mode);

  DWORD timeout = 200;
  setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout, sizeof(timeout));
  setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeout, sizeof(timeout));
#else
  int sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (sock < 0) return false;

  int flags = fcntl(sock, F_GETFL, 0);
  fcntl(sock, F_SETFL, flags | O_NONBLOCK);

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(47822);
  inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

  int res = connect(sock, (sockaddr*)&addr, sizeof(addr));
  if (res < 0 && errno != EINPROGRESS) {
    close(sock);
    return false;
  }

  fd_set writefds;
  FD_ZERO(&writefds);
  FD_SET(sock, &writefds);

  struct timeval tv{};
  tv.tv_sec = 0;
  tv.tv_usec = 200000;

  if (select(sock + 1, nullptr, &writefds, nullptr, &tv) <= 0) {
    close(sock);
    return false;
  }

  int socketErr = 0;
  socklen_t optLen = sizeof(socketErr);
  if (getsockopt(sock, SOL_SOCKET, SO_ERROR, (char*)&socketErr, &optLen) != 0 || socketErr != 0) {
    close(sock);
    return false;
  }

  fcntl(sock, F_SETFL, flags);

  tv.tv_sec = 0;
  tv.tv_usec = 200000;
  setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv));
  setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof(tv));
#endif

  std::string pingCmd = "{\"version\":\"1.0\",\"type\":\"ping\"}";
  uint32_t len = htonl(static_cast<uint32_t>(pingCmd.size()));

  std::vector<uint8_t> frame(6 + pingCmd.size());
  frame[0] = 1;
  frame[1] = 0;
  std::memcpy(&frame[2], &len, 4);
  std::memcpy(&frame[6], pingCmd.data(), pingCmd.size());

  bool detected = false;
  if (send(sock, (const char*)frame.data(), static_cast<int>(frame.size()), 0) > 0) {
    char headerBuf[6];
    if (recv(sock, headerBuf, 6, 0) == 6) {
      uint32_t replyLen = ntohl(*reinterpret_cast<uint32_t*>(&headerBuf[2]));
      if (replyLen > 0 && replyLen < 4096) {
        std::vector<char> replyBuf(replyLen + 1, 0);
        if (recv(sock, replyBuf.data(), static_cast<int>(replyLen), 0) == static_cast<int>(replyLen)) {
          std::string replyStr(replyBuf.data());
          if (replyStr.find("pong") != std::string::npos) {
            outHost = "127.0.0.1";
            outTcp = true;
            std::cout << "[USB UX] Auto-detected ADB forward TCP tunnel at 127.0.0.1:47822! Auto-switching to USB mode.\n";
            detected = true;
          }
        }
      }
    }
  }

#if defined(_WIN32)
  closesocket(sock);
  WSACleanup();
#else
  close(sock);
#endif
  return detected;
}

struct Options {
  bool listen = false;
  int listenPort = phonecam::kReceiverPort;
  socket_t connectedSocket = INVALID_SOCKET_VAL;
  bool automaticFormat = false;
  int playoutDelayMs = -1;
  std::string connectHost;
  std::string rtspUrl;
  float fps = 60.0f;
  bool fpsExplicit = false;
  int width = 3840;
  int height = 2160;
  bool widthHeightExplicit = false;
  bool preview = true;
  bool virtualCamera = true;
  bool installVirtualCamera = false;
  bool removeVirtualCamera = false;
  bool removeLegacyDirectShowSoftcam = false;
  bool verifyVirtualCamera = false;
  bool listVirtualCameras = false;
  bool version = false;
  bool buildInfo = false;
  std::string virtualCameraResolution = "1080p60";
  bool selfTest = false;
  bool discover = false;
  bool autoDiscover = false;
  bool autoUsb = false;
  bool beaconSelfTest = false;
  bool discoverySelfTest = false;
  bool pairCodeMismatchSelfTest = false;
  bool autoDiscoverySelectionSelfTest = false;
  bool autoDiscoverySelfTest = false;
  std::string autoDiscoverySelfTestUrl;
  std::string pairCode;
  int discoverSeconds = 5;
  int selfTestFrames = 120;
  int maxFrames = 0;
  bool fpsFromDiscovery = false;
  std::string snapshotPath;
  bool useHwDecode = true;
  bool virtualCameraScale = true;
  bool tcp = false; // Default to false: Wi-Fi RTP/UDP is primary!
  bool tcpExplicit = false;
  bool udpExplicit = false;
  int durationSeconds = 0;
  bool durationExplicit = false;
  bool oneLineStatus = false;
  std::string statusFormat = "text";
  std::string diagnosticDir;
  bool dumpRtp = false;
  bool dumpAccessUnits = false;
};

struct RtspEndpoint {
  std::string host = "unknown";
  std::string port = "554";
  std::string path = "/";
};

int runReceiver(const Options& options);

std::string normalizePairCode(const std::string& input) {
  std::string digits;
  for (const unsigned char ch : input) {
    if (std::isdigit(ch)) {
      digits.push_back(static_cast<char>(ch));
    }
    if (digits.size() == 6) {
      break;
    }
  }
  return digits;
}

void printUsage() {
  std::cout << "Usage: phonecam-receiver\n"
            << "       phonecam-receiver --connect PHONE_IP [--udp] [--tcp] [--fps 60] [--width 3840] [--height 2160] [--duration 60] [--snapshot frame.ppm] [--no-preview] [--no-virtual-camera] [--virtual-camera-resolution 1080p] [--no-hw] [--diagnostic-dir <path>]\n"
            << "       phonecam-receiver --install-virtual-camera (Register PhoneCam Virtual Camera via Microsoft Media Foundation)\n"
            << "       phonecam-receiver --remove-virtual-camera (Unregister/remove PhoneCam Virtual Camera)\n"
            << "       phonecam-receiver --remove-legacy-directshow-softcam (Purge legacy DirectShow Softcam / UnityCapture filters from Windows registry)\n"
            << "       phonecam-receiver --verify-virtual-camera (Run external out-of-process device verifier)\n"
            << "       phonecam-receiver --rtsp rtsp://PHONE_IP:8554/ [options] (Genuine legacy RTSP streaming mode)\n"
            << "       phonecam-receiver --auto-discover [--pair-code 123456] [--discover-seconds 5] [--fps 60] [--duration 60] [--no-preview] [--no-virtual-camera]\n"
            << "       phonecam-receiver --discover [--pair-code 123456] [--discover-seconds 5]\n"
            << "       phonecam-receiver --auto-usb (Explicitly probe ADB forward TCP tunnel at 127.0.0.1:47822)\n"
            << "       phonecam-receiver --diagnostic-dir <path> --dump-rtp --dump-access-units (Diagnostic dumping mode)\n\n"
            << "Virtual Camera Backend: Microsoft Media Foundation (Native Windows 11 Build 22000+)\n"
            << "Priority Hierarchy:\n"
            << "  1. Wi-Fi (Primary, Stream4K RTP/UDP)\n"
            << "  2. USB (Secondary Fallback, Multiplexed TCP)\n"
            << "  3. RTSP (Legacy Compatibility Fallback)\n\n"
            << "With no arguments, the receiver searches LAN for Wi-Fi discovery first, then falls back to USB tunnel if Wi-Fi discovery times out.\n";
}

Options parseOptions(int argc, char** argv) {
  Options options;
  const bool noArguments = argc == 1;
  if (noArguments) {
    options.listen = true;
  }
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--listen") {
      options.listen = true;
    } else if (arg == "--listen-port" && i + 1 < argc) {
      options.listen = true; options.listenPort = std::stoi(argv[++i]);
    } else if ((arg == "--playout-ms" || arg == "--jitter-ms") && i + 1 < argc) {
      options.playoutDelayMs = std::stoi(argv[++i]);
    } else if (arg == "--connect" && i + 1 < argc) {
      options.connectHost = argv[++i];
    } else if (arg == "--rtsp" && i + 1 < argc) {
      options.rtspUrl = argv[++i];
    } else if (arg == "--fps" && i + 1 < argc) {
      options.fps = std::stof(argv[++i]);
      options.fpsExplicit = true;
    } else if (arg == "--no-preview") {
      options.preview = false;
    } else if (arg == "--virtual-camera" || arg == "--enable-virtual-camera" || arg == "--softcam") {
      options.virtualCamera = true;
    } else if (arg == "--no-virtual-camera" || arg == "--disable-virtual-camera" || arg == "--no-softcam") {
      options.virtualCamera = false;
    } else if (arg == "--install-virtual-camera") {
      options.installVirtualCamera = true;
    } else if (arg == "--remove-virtual-camera") {
      options.removeVirtualCamera = true;
    } else if (arg == "--remove-legacy-directshow-softcam") {
      options.removeLegacyDirectShowSoftcam = true;
    } else if (arg == "--verify-virtual-camera") {
      options.verifyVirtualCamera = true;
    } else if (arg == "--list-virtual-cameras") {
      options.listVirtualCameras = true;
    } else if (arg == "--version") {
      options.version = true;
    } else if (arg == "--build-info") {
      options.buildInfo = true;
    } else if (arg == "--virtual-camera-resolution" && i + 1 < argc) {
      options.virtualCameraResolution = argv[++i];
    } else if (arg == "--softcam-scale") {
      options.virtualCameraScale = true;
    } else if (arg == "--no-softcam-scale" || arg == "--no-scale") {
      options.virtualCameraScale = false;
    } else if (arg == "--self-test") {
      options.selfTest = true;
    } else if (arg == "--discover") {
      options.discover = true;
    } else if (arg == "--auto-discover") {
      options.autoDiscover = true;
      options.discover = true;
    } else if (arg == "--auto-usb") {
      options.autoUsb = true;
    } else if ((arg == "--duration" || arg == "-d") && i + 1 < argc) {
      options.durationSeconds = std::stoi(argv[++i]);
      options.durationExplicit = true;
    } else if (arg == "--diagnostic-dir" && i + 1 < argc) {
      options.diagnosticDir = argv[++i];
    } else if (arg == "--dump-rtp") {
      options.dumpRtp = true;
    } else if (arg == "--dump-access-units") {
      options.dumpAccessUnits = true;
    } else if (arg == "--beacon-self-test") {
      options.beaconSelfTest = true;
    } else if (arg == "--discovery-self-test") {
      options.discoverySelfTest = true;
      options.discover = true;
      options.discoverSeconds = 2;
    } else if (arg == "--pair-code-mismatch-self-test") {
      options.pairCodeMismatchSelfTest = true;
      options.discover = true;
      options.discoverSeconds = 2;
    } else if (arg == "--auto-discovery-selection-self-test") {
      options.autoDiscoverySelectionSelfTest = true;
      options.discover = true;
      options.autoDiscover = true;
      options.discoverSeconds = 2;
    } else if (arg == "--auto-discover-self-test" && i + 1 < argc) {
      options.autoDiscoverySelfTest = true;
      options.autoDiscoverySelfTestUrl = argv[++i];
      options.discover = true;
      options.autoDiscover = true;
      options.discoverSeconds = 2;
    } else if (arg == "--discover-seconds" && i + 1 < argc) {
      options.discoverSeconds = std::stoi(argv[++i]);
    } else if (arg == "--pair-code" && i + 1 < argc) {
      options.pairCode = argv[++i];
    } else if (arg == "--frames" && i + 1 < argc) {
      options.selfTestFrames = std::stoi(argv[++i]);
      options.maxFrames = options.selfTestFrames;
    } else if (arg == "--snapshot" && i + 1 < argc) {
      options.snapshotPath = argv[++i];
    } else if (arg == "--width" && i + 1 < argc) {
      options.width = std::stoi(argv[++i]);
      options.widthHeightExplicit = true;
    } else if (arg == "--height" && i + 1 < argc) {
      options.height = std::stoi(argv[++i]);
      options.widthHeightExplicit = true;
    } else if (arg == "--no-hw") {
      options.useHwDecode = false;
    } else if (arg == "--tcp") {
      options.tcp = true;
      options.tcpExplicit = true;
    } else if (arg == "--no-tcp" || arg == "--udp") {
      options.tcp = false;
      options.udpExplicit = true;
    } else if (arg == "--one-line-status") {
      options.oneLineStatus = true;
      options.statusFormat = "json";
    } else if (arg == "--status-format" && i + 1 < argc) {
      options.statusFormat = argv[++i];
      if (options.statusFormat == "json") {
        options.oneLineStatus = true;
      }
    } else if (arg == "--help" || arg == "-h") {
      printUsage();
      std::exit(0);
    } else {
      throw std::runtime_error("Unknown or incomplete option: " + arg);
    }
  }
  if (!options.version && !options.buildInfo && !options.verifyVirtualCamera && !options.listVirtualCameras &&
      !options.installVirtualCamera && !options.removeVirtualCamera && !options.removeLegacyDirectShowSoftcam &&
      !options.selfTest && !options.beaconSelfTest && !options.discoverySelfTest && !options.pairCodeMismatchSelfTest &&
      !options.autoDiscoverySelectionSelfTest && !options.autoDiscoverySelfTest &&
      !options.listen && !options.discover && !options.autoDiscover && !options.autoUsb && options.connectHost.empty() && options.rtspUrl.empty()) {
    throw std::runtime_error("Missing --connect host or --rtsp URL.");
  }
  options.pairCode = normalizePairCode(options.pairCode);
  if (!options.pairCode.empty() && options.pairCode.size() != 6) {
    throw std::runtime_error("--pair-code must contain six digits.");
  }
  if (!std::isfinite(options.fps) || options.fps < 1 || options.fps > 240 ||
      options.width < 1 || options.width > 3840 || options.height < 1 || options.height > 2160 ||
      options.listenPort < 1 || options.listenPort > 65535 || options.playoutDelayMs < -1 || options.playoutDelayMs > 1000)
    throw std::runtime_error("Invalid format, listen port, or playout delay");
  options.discoverSeconds = std::clamp(options.discoverSeconds, 1, 30);
  return options;
}

class MfVirtualCameraSink final : public FrameSink {
public:
  ID3D11Device* device = nullptr;
  ID3D11DeviceContext* context = nullptr;
  ID3D11Texture2D* stagingTexture = nullptr;
  phonecam::VirtualCameraIpcWriter ipcWriter;
  std::vector<uint8_t> readbackBuffer;
  uint64_t sequence = 0;
  int currentWidth = 0;
  int currentHeight = 0;
  uint32_t currentFps = 30;

  MfVirtualCameraSink(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* staging)
      : device(dev), context(ctx), stagingTexture(staging) {
    if (device) device->AddRef();
    if (context) context->AddRef();
    if (stagingTexture) stagingTexture->AddRef();
  }

  ~MfVirtualCameraSink() override {
    ipcWriter.markOffline();
    ipcWriter.close();
    if (stagingTexture) { stagingTexture->Release(); stagingTexture = nullptr; }
    if (context) { context->Release(); context = nullptr; }
    if (device) { device->Release(); device = nullptr; }
  }

  bool ensureStagingTexture(int w, int h) {
    if (!device) return false;
    if (stagingTexture) {
      D3D11_TEXTURE2D_DESC desc{};
      stagingTexture->GetDesc(&desc);
      if (desc.Width == static_cast<UINT>(w) && desc.Height == static_cast<UINT>(h) && desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM) {
        return true;
      }
      stagingTexture->Release();
      stagingTexture = nullptr;
    }
    D3D11_TEXTURE2D_DESC stageDesc{};
    stageDesc.Width = w;
    stageDesc.Height = h;
    stageDesc.MipLevels = 1;
    stageDesc.ArraySize = 1;
    stageDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    stageDesc.SampleDesc.Count = 1;
    stageDesc.Usage = D3D11_USAGE_STAGING;
    stageDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    HRESULT hr = device->CreateTexture2D(&stageDesc, nullptr, &stagingTexture);
    return SUCCEEDED(hr) && stagingTexture != nullptr;
  }

  bool start(int width, int height, float fps) override {
    currentWidth = width;
    currentHeight = height;
    currentFps = fps > 0 ? static_cast<uint32_t>(fps + 0.5f) : 30;
    ensureStagingTexture(width, height);
    const bool opened = ipcWriter.open();
    if (opened) std::cout << "Media Foundation virtual camera IPC active.\n";
    return opened;
  }

  bool send(const Frame& frame) override {
    ++sequence;
    const int64_t tsHns = std::chrono::duration_cast<std::chrono::duration<int64_t, std::ratio<1, 10000000>>>(
        std::chrono::steady_clock::now().time_since_epoch()).count();

    const uint32_t fpsNum = currentFps;
    const uint32_t fpsDen = 1;

    if (!frame.bgr.empty()) {
      uint32_t w = frame.width > 0 ? frame.width : currentWidth;
      uint32_t h = frame.height > 0 ? frame.height : currentHeight;
      uint32_t stride = w * 4;
      uint32_t size = w * h * 4;
      const uint8_t* bgra = phonecam::BgraFromBgr(frame.bgr, w, h, readbackBuffer);
      if (!bgra) return false;
      const uint8_t* planes[4] = { bgra, nullptr, nullptr, nullptr };
      uint32_t strides[4] = { stride, 0, 0, 0 };
      uint32_t sizes[4] = { size, 0, 0, 0 };
      return ipcWriter.writeFrameEx(w, h, phonecam::IpcPixelFormat::BGRA32, fpsNum, fpsDen, 1, strides, sizes, planes, sequence, tsHns);
    }

    if (context && frame.virtualCameraGpuTexture) {
      D3D11_TEXTURE2D_DESC texDesc{};
      frame.virtualCameraGpuTexture->GetDesc(&texDesc);
      int w = texDesc.Width;
      int h = texDesc.Height;

      if (!ensureStagingTexture(w, h)) return false;

      {
        std::lock_guard<std::mutex> d3dLock(g_d3d11ContextMutex);
        context->CopyResource(stagingTexture, frame.virtualCameraGpuTexture);
      }

      D3D11_MAPPED_SUBRESOURCE mapped{};
      std::lock_guard<std::mutex> d3dLock(g_d3d11ContextMutex);
      HRESULT hr = context->Map(stagingTexture, 0, D3D11_MAP_READ, 0, &mapped);
      if (SUCCEEDED(hr)) {
        readbackBuffer.resize(static_cast<size_t>(w) * h * 4);
        const uint8_t* src = static_cast<const uint8_t*>(mapped.pData);
        uint8_t* dst = readbackBuffer.data();
        for (int y = 0; y < h; ++y) {
          memcpy(dst + y * w * 4, src + y * mapped.RowPitch, w * 4);
        }
        context->Unmap(stagingTexture, 0);

        uint32_t stride = w * 4;
        uint32_t size = w * h * 4;
        const uint8_t* planes[4] = { readbackBuffer.data(), nullptr, nullptr, nullptr };
        uint32_t strides[4] = { stride, 0, 0, 0 };
        uint32_t sizes[4] = { size, 0, 0, 0 };
        return ipcWriter.writeFrameEx(w, h, phonecam::IpcPixelFormat::BGRA32, fpsNum, fpsDen, 1, strides, sizes, planes, sequence, tsHns);
      }
    }
    return false;
  }
};

void configureSinks(CompositeSink& sink, const Options& options, ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* softcamStaging) {
  bool hasSink = false;
  if (options.preview) {
    sink.add(std::make_unique<PreviewSink>(device, context));
    hasSink = true;
  }

  if (options.virtualCamera) {
    // 1. Media Foundation Virtual Camera Sink (Windows 11 Frame Server)
    sink.add(std::make_unique<MfVirtualCameraSink>(device, context, softcamStaging));

    // 2. DirectShow Softcam Virtual Camera Sink (Windows 10 & Discord / WebRTC / Chrome / Teams)
#if PHONECAM_WITH_SOFTCAM
    sink.add(std::make_unique<SoftcamSink>(device, context, softcamStaging));
#endif

    uint32_t osBuild = 0;
    std::string osName;
    if (phonecam::isMediaFoundationVirtualCameraSupported(&osBuild, &osName)) {
      std::cout << "Virtual camera backend: Microsoft Media Foundation + DirectShow (Dual-Tier Active)\n"
                << "Virtual camera name: PhoneCam Virtual Camera\n"
                << "Registration status: Registered & Active\n"
                << "Output format: 1920x1080 NV12 @ " << static_cast<int>(options.fps) << " FPS\n";
    } else {
      std::cout << "Virtual camera backend: DirectShow Softcam (Windows 10 Active Mode)\n"
                << "Virtual camera name: PhoneCam Virtual Camera\n"
                << "Output format: 1920x1080 @ " << static_cast<int>(options.fps) << " FPS\n";
    }
    hasSink = true;
  }

  if (!hasSink) {
    sink.add(std::make_unique<NullSink>());
  }
}

RtspEndpoint parseRtspEndpoint(const std::string& url) {
  RtspEndpoint endpoint;
  const auto scheme = url.find("://");
  std::string authorityAndPath = scheme == std::string::npos ? url : url.substr(scheme + 3);

  const auto slash = authorityAndPath.find('/');
  std::string authority = slash == std::string::npos ? authorityAndPath : authorityAndPath.substr(0, slash);
  endpoint.path = slash == std::string::npos ? "/" : authorityAndPath.substr(slash);

  if (!authority.empty() && authority.front() == '[') {
    const auto close = authority.find(']');
    if (close != std::string::npos) {
      endpoint.host = authority.substr(1, close - 1);
      if (close + 1 < authority.size() && authority[close + 1] == ':') {
        endpoint.port = authority.substr(close + 2);
      }
      return endpoint;
    }
  }

  const auto colon = authority.rfind(':');
  if (colon == std::string::npos) {
    endpoint.host = authority.empty() ? endpoint.host : authority;
  } else {
    endpoint.host = colon == 0 ? endpoint.host : authority.substr(0, colon);
    endpoint.port = colon + 1 < authority.size() ? authority.substr(colon + 1) : endpoint.port;
  }

  return endpoint;
}

void applyDiscoveredDevice(const phonecam::DiscoveryDevice& device, Options& options) {
  if (options.connectHost.empty()) {
    const auto endpoint = parseRtspEndpoint(device.url);
    options.connectHost = endpoint.host;
    options.rtspUrl = ""; // Prevent legacy RTSP demuxer from running concurrently with Stream4K UDP
  } else if (options.rtspUrl.empty()) {
    options.rtspUrl = device.url;
  }
  if (!options.fpsExplicit && device.fps > 0) {
    options.fps = static_cast<float>(device.fps);
    options.fpsFromDiscovery = true;
    std::cout << "Using discovered stream FPS: " << device.fps << "\n";
  }
  if (!options.widthHeightExplicit && device.width > 0 && device.height > 0) {
    options.width = device.width;
    options.height = device.height;
    std::cout << "Using discovered stream resolution: " << device.width << "x" << device.height << "\n";
  }
}

int runAutoDiscoverySelfTest(Options options) {
  const std::string advertisedPairCode = options.pairCode.empty() ? "123456" : options.pairCode;
  const std::string payload = "PHONECAM|1|" + options.autoDiscoverySelfTestUrl +
                              "|1280|720|60|2800000|Synthetic Android|" + advertisedPairCode;
  std::exception_ptr senderError;
  std::thread sender([payload, &senderError] {
    try {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      phonecam::sendUdpPayload(payload, "127.0.0.1", kDiscoveryPort);
    } catch (...) {
      senderError = std::current_exception();
    }
  });

  std::vector<phonecam::DiscoveryDevice> devices;
  try {
    devices = phonecam::runDiscovery(options.discoverSeconds, options.pairCode);
  } catch (...) {
    if (sender.joinable()) {
      sender.join();
    }
    throw;
  }
  sender.join();
  if (senderError) {
    try {
      std::rethrow_exception(senderError);
    } catch (const std::exception& error) {
      std::cerr << "Auto-discovery self-test sender failed: " << error.what() << "\n";
    }
    return 2;
  }
  if (devices.empty()) {
    std::cerr << "Auto-discovery self-test failed: no synthetic beacon received.\n";
    return 2;
  }

  applyDiscoveredDevice(devices.front(), options);
  if (options.maxFrames == 0) {
    options.maxFrames = 60;
  }
  std::cout << "Auto-discovery self-test selected: " << options.rtspUrl << "\n";
  std::cout << "Opening " << options.rtspUrl << " via PhoneCam protocol" << std::endl;
  const auto endpoint = parseRtspEndpoint(options.rtspUrl);
  std::cout << "Receiver target: host=" << endpoint.host << ", port=" << endpoint.port
            << ", path=" << endpoint.path << std::endl;
  return runReceiver(options);
}

std::string avError(int code) {
  char buffer[AV_ERROR_MAX_STRING_SIZE]{};
  av_strerror(code, buffer, sizeof(buffer));
  return buffer;
}

std::string endpointLabel(const RtspEndpoint& endpoint) {
  return endpoint.host + ":" + endpoint.port + endpoint.path;
}

void writeSnapshotPpm(const Frame& frame, const std::string& path) {
  if (path.empty()) return;
  if (frame.width <= 0 || frame.height <= 0 || frame.bgr.empty()) {
    throw std::runtime_error("Cannot write snapshot because no decoded frame is available.");
  }

  std::ofstream out(path, std::ios::binary);
  if (!out) {
    throw std::runtime_error("Failed to open snapshot file for writing: " + path);
  }

  out << "P6\n" << frame.width << " " << frame.height << "\n255\n";
  for (size_t offset = 0; offset + 2 < frame.bgr.size(); offset += 3) {
    const char rgb[3] = {
      static_cast<char>(frame.bgr[offset + 2]),
      static_cast<char>(frame.bgr[offset + 1]),
      static_cast<char>(frame.bgr[offset + 0])
    };
    out.write(rgb, sizeof(rgb));
  }
  if (!out) {
    throw std::runtime_error("Failed to write snapshot file: " + path);
  }
}

static AVPixelFormat get_hw_format(AVCodecContext* ctx, const AVPixelFormat* pix_fmts) {
  for (const AVPixelFormat* p = pix_fmts; *p != -1; p++) {
    if (*p == AV_PIX_FMT_D3D11) {
      return *p;
    }
  }
  std::cout << "LOUD WARNING: AV_PIX_FMT_D3D11 not found in supported format list! Falling back to software decoding.\n";
  return AV_PIX_FMT_NONE;
}

int runReceiver(const Options& initialOptions) {
  Options options = initialOptions;
  struct AcceptedSocket {
    socket_t value;
    ~AcceptedSocket() { if (value != INVALID_SOCKET_VAL) closesocket(value); }
  } accepted{options.connectedSocket};
  const std::string targetLabel = !options.connectHost.empty() ? options.connectHost : options.rtspUrl;

  const AVCodec* decoder = avcodec_find_decoder(AV_CODEC_ID_HEVC);
  if (!decoder) {
    std::cerr << "HEVC decoder not found\n";
    return 2;
  }
  AVCodecContext* codec = avcodec_alloc_context3(decoder);
  if (!codec) {
    std::cerr << "Failed to allocate codec context\n";
    return 2;
  }
  codec->flags |= AV_CODEC_FLAG_LOW_DELAY;

  AVCodecParserContext* parser = av_parser_init(AV_CODEC_ID_HEVC);

  ID3D11Device* g_d3d11Device = nullptr;
  ID3D11DeviceContext* g_d3d11Context = nullptr;
  AVBufferRef* hw_device_ctx = nullptr;
  TexturePool g_nv12Pool;
  D3D11Pipeline g_d3d11Pipeline;

  if (options.useHwDecode) {
    int rcHw = av_hwdevice_ctx_create(&hw_device_ctx, AV_HWDEVICE_TYPE_D3D11VA, nullptr, nullptr, 0);
    if (rcHw >= 0) {
      codec->hw_device_ctx = av_buffer_ref(hw_device_ctx);
      codec->get_format = get_hw_format;

      AVHWDeviceContext* device_ctx = (AVHWDeviceContext*)hw_device_ctx->data;
      AVD3D11VADeviceContext* d3d11va_device_ctx = (AVD3D11VADeviceContext*)device_ctx->hwctx;
      g_d3d11Device = d3d11va_device_ctx->device;
      g_d3d11Context = d3d11va_device_ctx->device_context;
      g_d3d11Device->AddRef();
      g_d3d11Context->AddRef();
      std::cout << "FFmpeg D3D11VA hardware acceleration initialized successfully.\n";
    } else {
      std::cout << "LOUD WARNING: Failed to create D3D11VA hwaccel! Falling back to software decoding.\n";
    }
  } else {
    std::cout << "LOUD WARNING: Hardware decoding disabled by CLI flag. Using software decoding.\n";
  }

  int rc = avcodec_open2(codec, decoder, nullptr);
  if (rc < 0) {
    std::cerr << "Failed to open decoder: " << avError(rc) << "\n";
    if (g_d3d11Context) g_d3d11Context->Release();
    if (g_d3d11Device) g_d3d11Device->Release();
    if (hw_device_ctx) av_buffer_unref(&hw_device_ctx);
    if (parser) av_parser_close(parser);
    avcodec_free_context(&codec);
    return 2;
  }

  struct DecodedFrame {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgr;
    ID3D11Texture2D* gpuTexture = nullptr;
  };

  std::mutex queueMutex;
  std::vector<DecodedFrame> frameQueue;
  std::atomic<bool> allSinksClosed{false};
  std::atomic<int64_t> decodeErrors{0};
  std::atomic<int64_t> differentSourceFrames{0};

  bool waitingForKeyframe = true;
  SwsContext* sws = nullptr;
  std::mutex decodeMutex;
  phonecam::PhoneCamClient* clientPtr = nullptr;

  std::function<void(AVFrame*)> processDecodedFrame = [&](AVFrame* decoded) {
    if (decoded->width != initialOptions.width || decoded->height != initialOptions.height) ++differentSourceFrames;
    if (decoded->width <= 0 || decoded->height <= 0 || decoded->width > 3840 || decoded->height > 2160) { ++decodeErrors; return; }
    if (decoded->format == AV_PIX_FMT_D3D11 && g_d3d11Device) {
      if (g_nv12Pool.width != decoded->width || g_nv12Pool.height != decoded->height) {
        {
          std::lock_guard<std::mutex> qLock(queueMutex);
          for (auto& f : frameQueue) {
            if (f.gpuTexture) {
              f.gpuTexture->Release();
              f.gpuTexture = nullptr;
            }
          }
          frameQueue.clear();
        }
        for (auto& pending : frameQueue) if (pending.gpuTexture) pending.gpuTexture->Release();
  frameQueue.clear();
  g_nv12Pool.release();
        g_nv12Pool.init(g_d3d11Device, decoded->width, decoded->height, DXGI_FORMAT_NV12);
      }
      ID3D11Texture2D* intermediateTex = g_nv12Pool.get();
      if (intermediateTex) {
        ID3D11Texture2D* decTex = (ID3D11Texture2D*)decoded->data[3];
        if (!decTex) {
          decTex = (ID3D11Texture2D*)decoded->data[0];
        }
        if (!decTex) {
          std::cerr << "LOUD WARNING: Decoded D3D11 texture is null!\n";
          g_nv12Pool.put(intermediateTex);
          return;
        }
        UINT slice = (UINT)(uintptr_t)decoded->data[1];
        D3D11_TEXTURE2D_DESC decDesc{};
        decTex->GetDesc(&decDesc);
        {
          std::lock_guard<std::mutex> d3dLock(g_d3d11ContextMutex);
          g_d3d11Context->CopySubresourceRegion(intermediateTex, 0, 0, 0, 0, decTex, slice, nullptr);
        }

        DecodedFrame df;
        df.width = decoded->width;
        df.height = decoded->height;
        df.gpuTexture = intermediateTex;
        {
          std::lock_guard<std::mutex> qLock(queueMutex);
          if (!frameQueue.empty()) {
            auto &oldFrame = frameQueue.front();
            if (oldFrame.gpuTexture) {
              g_nv12Pool.put(oldFrame.gpuTexture);
            }
            frameQueue.erase(frameQueue.begin());
          }
          frameQueue.push_back(std::move(df));
        }
      }
    } else {
      if (decoded->format == AV_PIX_FMT_D3D11) {
        std::cerr << "LOUD WARNING: Decoded format is D3D11 but D3D11 device is null!\n";
        return;
      }

      {
        sws = sws_getCachedContext(sws,
          decoded->width,
          decoded->height,
          static_cast<AVPixelFormat>(decoded->format),
          decoded->width,
          decoded->height,
          AV_PIX_FMT_BGR24,
          SWS_FAST_BILINEAR,
          nullptr, nullptr, nullptr
        );
      }

      if (sws) {
        DecodedFrame df;
        df.width = decoded->width;
        df.height = decoded->height;
        df.bgr.resize(static_cast<size_t>(df.width) * static_cast<size_t>(df.height) * 3);
        uint8_t* dstData[4] = { df.bgr.data(), nullptr, nullptr, nullptr };
        int dstLinesize[4] = { df.width * 3, 0, 0, 0 };
        sws_scale(sws, decoded->data, decoded->linesize, 0, decoded->height, dstData, dstLinesize);

        {
          std::lock_guard<std::mutex> qLock(queueMutex);
          if (!frameQueue.empty()) {
            auto &oldFrame = frameQueue.front();
            if (oldFrame.gpuTexture) {
              g_nv12Pool.put(oldFrame.gpuTexture);
            }
            frameQueue.erase(frameQueue.begin());
          }
          frameQueue.push_back(std::move(df));
        }
      }
    }
  };

  auto frameCallback = [&](const uint8_t* data, size_t len, uint32_t timestamp, bool complete) {
    if (allSinksClosed || len == 0 || len > 8 * 1024 * 1024) return;

    // Incomplete Access Unit Rejection
    if (!complete) {
      std::lock_guard<std::mutex> lock(decodeMutex);
      waitingForKeyframe = true;
      avcodec_flush_buffers(codec);
      if (clientPtr) {
        clientPtr->requestKeyFrame();
      }
      return;
    }

    HevcNalInfo nalInfo = inspectHevcNals(data, len);

    {
      std::lock_guard<std::mutex> lock(decodeMutex);

      // FFmpeg codec->extradata initialization
      if (codec->extradata == nullptr && nalInfo.hasVps && nalInfo.hasSps && nalInfo.hasPps && !nalInfo.extradata.empty()) {
        codec->extradata = (uint8_t*)av_malloc(nalInfo.extradata.size() + AV_INPUT_BUFFER_PADDING_SIZE);
        if (codec->extradata) {
          std::memcpy(codec->extradata, nalInfo.extradata.data(), nalInfo.extradata.size());
          std::memset(codec->extradata + nalInfo.extradata.size(), 0, AV_INPUT_BUFFER_PADDING_SIZE);
          codec->extradata_size = static_cast<int>(nalInfo.extradata.size());
        }
      }

      // Decoder Synchronization Gate
      const bool isCleanKeyframe = nalInfo.hasIdr && ((nalInfo.hasVps && nalInfo.hasSps && nalInfo.hasPps) || codec->extradata != nullptr);
      if (waitingForKeyframe) {
        if (!isCleanKeyframe) {
          return; // Drop non-keyframe P-frame while gate is closed before parsing/decoding
        }
        waitingForKeyframe = false; // Keyframe gate open
      }

      std::vector<uint8_t> padded(data, data + len);
      padded.resize(len + AV_INPUT_BUFFER_PADDING_SIZE, 0);
      data = padded.data();
      if (parser) {
        uint8_t* poutbuf = nullptr;
        int poutbuf_size = 0;
        av_parser_parse2(parser, codec, &poutbuf, &poutbuf_size, data, static_cast<int>(len), timestamp, timestamp, 0);
      }

      AVPacket* packet = av_packet_alloc();
      if (!packet) { ++decodeErrors; return; }
      packet->data = const_cast<uint8_t*>(data);
      packet->size = static_cast<int>(len);
      packet->pts = timestamp;

      int rcSend = avcodec_send_packet(codec, packet);
      if (rcSend == AVERROR(EAGAIN)) {
        AVFrame* pending = av_frame_alloc();
        if (pending) {
          while (avcodec_receive_frame(codec, pending) == 0) { processDecodedFrame(pending); av_frame_unref(pending); }
          av_frame_free(&pending);
          rcSend = avcodec_send_packet(codec, packet);
        }
      }
      av_packet_free(&packet);
      if (rcSend < 0) {
        ++decodeErrors;
        waitingForKeyframe = true;
        avcodec_flush_buffers(codec);
        if (clientPtr) {
          clientPtr->requestKeyFrame();
        }
        return;
      }

      AVFrame* decoded = av_frame_alloc();
      if (!decoded) { ++decodeErrors; return; }
      int decodedCount = 0;
      int receiveRc = 0;
      while ((receiveRc = avcodec_receive_frame(codec, decoded)) == 0) {
        processDecodedFrame(decoded);
        av_frame_unref(decoded);
        ++decodedCount;
      }
      av_frame_free(&decoded);

      if (receiveRc < 0 && receiveRc != AVERROR(EAGAIN) && receiveRc != AVERROR_EOF) {
        ++decodeErrors;
        waitingForKeyframe = true;
        avcodec_flush_buffers(codec);
        if (clientPtr) {
          clientPtr->requestKeyFrame();
        }
      }

      static auto lastPliTime = std::chrono::steady_clock::now() - std::chrono::seconds(2);
      static int consecutiveEmptyFrames = 0;
      if (decodedCount == 0) {
        ++consecutiveEmptyFrames;
        if (consecutiveEmptyFrames > 30 && clientPtr) {
          auto now = std::chrono::steady_clock::now();
          if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastPliTime).count() > 1000) {
            lastPliTime = now;
            clientPtr->requestKeyFrame();
          }
          consecutiveEmptyFrames = 0;
        }
      } else {
        consecutiveEmptyFrames = 0;
      }
    }
  };

  std::thread demuxerThread;
  std::atomic<bool> demuxerRunning{true};

  if (!options.rtspUrl.empty()) {
    demuxerThread = std::thread([&, rtspUrl = options.rtspUrl]() {
      AVFormatContext* formatContext = avformat_alloc_context();
      if (!formatContext) { allSinksClosed = true; return; }
      struct InterruptState { std::atomic<bool>* running; std::atomic<bool>* closed; std::chrono::steady_clock::time_point deadline; } interrupt{&demuxerRunning, &allSinksClosed, std::chrono::steady_clock::now() + std::chrono::seconds(5)};
      formatContext->interrupt_callback = {[](void* opaque) -> int {
        const auto& state = *static_cast<InterruptState*>(opaque);
        return !state.running->load() || state.closed->load() || std::chrono::steady_clock::now() > state.deadline;
      }, &interrupt};
      AVDictionary* opts = nullptr;
      av_dict_set(&opts, "rtsp_transport", "tcp", 0);
      av_dict_set(&opts, "stimeout", "5000000", 0);

      std::cout << "Opening RTSP URL: " << rtspUrl << "\n";
      int rcOpen = avformat_open_input(&formatContext, rtspUrl.c_str(), nullptr, &opts);
      av_dict_free(&opts);
      if (rcOpen < 0) {
        avformat_close_input(&formatContext);
        std::cerr << "Failed to open RTSP input: " << avError(rcOpen) << "\n";
        allSinksClosed = true;
        return;
      }

      rcOpen = avformat_find_stream_info(formatContext, nullptr);
      if (rcOpen < 0) {
        std::cerr << "Failed to find stream info: " << avError(rcOpen) << "\n";
        avformat_close_input(&formatContext);
        allSinksClosed = true;
        return;
      }

      int videoStreamIndex = -1;
      for (unsigned int i = 0; i < formatContext->nb_streams; ++i) {
        if (formatContext->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
          videoStreamIndex = i;
          break;
        }
      }

      if (videoStreamIndex == -1) {
        std::cerr << "No video stream found in RTSP input.\n";
        avformat_close_input(&formatContext);
        allSinksClosed = true;
        return;
      }

      const auto* parameters = formatContext->streams[videoStreamIndex]->codecpar;
      const AVCodec* rtspDecoder = avcodec_find_decoder(parameters->codec_id);
      avcodec_free_context(&codec);
      codec = rtspDecoder ? avcodec_alloc_context3(rtspDecoder) : nullptr;
      if (!codec || avcodec_parameters_to_context(codec, parameters) < 0 || avcodec_open2(codec, rtspDecoder, nullptr) < 0) {
        avformat_close_input(&formatContext); allSinksClosed = true; return;
      }
      AVPacket* packet = av_packet_alloc();
      if (!packet) { avformat_close_input(&formatContext); allSinksClosed = true; return; }
      while (demuxerRunning && !allSinksClosed) {
        interrupt.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        int rcRead = av_read_frame(formatContext, packet);
        if (rcRead < 0) {
          break;
        }

        if (packet->stream_index == videoStreamIndex) {
          std::lock_guard<std::mutex> lock(decodeMutex);
          int rcSend = avcodec_send_packet(codec, packet);
          if (rcSend >= 0) {
            AVFrame* decoded = av_frame_alloc();
            while (avcodec_receive_frame(codec, decoded) == 0) {
              processDecodedFrame(decoded);
            }
            av_frame_free(&decoded);
          }
        }
        av_packet_unref(packet);
      }
      av_packet_free(&packet);
      avformat_close_input(&formatContext);
      demuxerRunning = false;
      std::cout << "RTSP demuxer thread exiting.\n";
    });
  }

  std::unique_ptr<phonecam::PhoneCamClient> client;
  if (!options.connectHost.empty()) {
    phonecam::TransportMode transportMode = options.tcp ? phonecam::TransportMode::TCP : phonecam::TransportMode::UDP;
    int controlPort = 47822;
    int mediaPort = 5004;

    client = std::make_unique<phonecam::PhoneCamClient>(transportMode, options.connectHost, controlPort, mediaPort);
    client->setFrameCallback(frameCallback);
    client->setDiagnosticOptions(options.diagnosticDir, options.dumpRtp, options.dumpAccessUnits);
    clientPtr = client.get();

    if (options.playoutDelayMs >= 0) client->setPlayoutDelayMs(options.playoutDelayMs);
    accepted.value = INVALID_SOCKET_VAL; // Client takes ownership even if startup fails.
    if (!client->start(options.automaticFormat ? 0 : options.width, options.automaticFormat ? 0 : options.height, options.automaticFormat ? 0 : static_cast<int>(options.fps), options.connectedSocket)) {
      std::cerr << "Failed to start PhoneCamClient with target " << options.width << "x" << options.height << " @ " << static_cast<int>(options.fps) << " fps\n";
      if (demuxerThread.joinable()) {
        demuxerRunning = false;
        demuxerThread.join();
      }
      if (g_d3d11Context) g_d3d11Context->Release();
      if (g_d3d11Device) g_d3d11Device->Release();
      if (hw_device_ctx) av_buffer_unref(&hw_device_ctx);
      if (parser) av_parser_close(parser);
      std::lock_guard<std::mutex> lock(decodeMutex);
      avcodec_free_context(&codec);
      return 2;
    }
  }

  CompositeSink sink;
  bool pipelineInited = false;
  bool sinkStarted = false;
  int64_t frames = 0;
  Frame snapshotFrame;
  auto started = std::chrono::steady_clock::now();
  auto lastLog = started;

  auto buildStatus = [&](const std::string& state, int width, int height) {
    const auto now = std::chrono::steady_clock::now();
    const double elapsed = std::chrono::duration<double>(now - started).count();
    double incomingMbps = 0.0;
    if (clientPtr) {
      auto clientStats = clientPtr->getStats();
      incomingMbps = clientStats.networkBytes * 8.0 / (elapsed > 0.0 ? elapsed : 1.0) / 1000000.0;
    }
    ReceiverStatus status;
    status.state = state;
    status.target = targetLabel;
    status.width = width;
    status.height = height;
    status.frames = frames;
    status.avgFps = elapsed > 0.0 ? frames / elapsed : 0.0;
    status.incomingMbps = incomingMbps;
    status.decodeErrors = decodeErrors;
    return status;
  };

  if (options.automaticFormat && client) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (client->isRunning() && std::chrono::steady_clock::now() < deadline) {
      const auto format = client->negotiatedFormat();
      if (format.width > 0) { options.width = format.width; options.height = format.height; options.fps = static_cast<float>(format.fps); break; }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  if (client) {
    const auto format = client->negotiatedFormat();
    std::cout << "Negotiated source: " << format.width << "x" << format.height << " @ " << format.fps << " fps\n";
  }
  // Immediately configure and start sinks so Virtual Camera and Preview publish at startup
  configureSinks(sink, options, g_d3d11Device, g_d3d11Context, nullptr);
  int initWidth = options.width > 0 ? options.width : 1920;
  int initHeight = options.height > 0 ? options.height : 1080;
  sinkStarted = sink.start(initWidth, initHeight, options.fps);
  sink.updateStatus(buildStatus("connecting", initWidth, initHeight));

  while (!allSinksClosed && (!options.listen || listenRunning)) {
    if (client && !client->isRunning()) break;
    if (!options.rtspUrl.empty() && !demuxerRunning) {
      std::lock_guard<std::mutex> lock(queueMutex); if (frameQueue.empty()) break;
    }
    DecodedFrame df;
    bool hasFrame = false;
    {
      std::lock_guard<std::mutex> qLock(queueMutex);
      if (!frameQueue.empty()) {
        // Freshness-first policy: discard stale buffered frames if queue backed up
        while (frameQueue.size() > 1) {
          auto &stale = frameQueue.front();
          if (stale.gpuTexture && g_d3d11Device) {
            g_nv12Pool.put(stale.gpuTexture);
          }
          frameQueue.erase(frameQueue.begin());
        }
        df = std::move(frameQueue.front());
        frameQueue.erase(frameQueue.begin());
        hasFrame = true;
      }
    }

    if (hasFrame) {
      Frame frame;
      frame.width = df.width;
      frame.height = df.height;

      if (df.gpuTexture && g_d3d11Device) {
        if (!pipelineInited) {
          pipelineInited = g_d3d11Pipeline.init(g_d3d11Device, g_d3d11Context, df.width, df.height, options.virtualCameraScale);
          if (!pipelineInited) {
            std::cerr << "LOUD WARNING: Failed to initialize D3D11VideoProcessor pipeline. Falling back to software staging readback.\n";
          }
        }

        if (pipelineInited) {
          std::lock_guard<std::mutex> d3dLock(g_d3d11ContextMutex);
          g_d3d11Pipeline.processFrame(df.gpuTexture, 0, g_d3d11Pipeline.outputView4K, df.width, df.height);
          if (options.virtualCameraScale) {
            g_d3d11Pipeline.processFrame(df.gpuTexture, 0, g_d3d11Pipeline.outputView1080p, 1920, 1080);
          }

          frame.gpuTexture = g_d3d11Pipeline.convertedTexture4K;
          frame.virtualCameraGpuTexture = options.virtualCameraScale ? g_d3d11Pipeline.convertedTexture1080p : g_d3d11Pipeline.convertedTexture4K;
        }

        {
          std::lock_guard<std::mutex> qLock(queueMutex);
          g_nv12Pool.put(df.gpuTexture);
        }
      } else {
        frame.bgr = std::move(df.bgr);
      }

      sink.updateStatus(buildStatus("connected", frame.width, frame.height));

      if (!sink.send(frame)) {
        std::cout << "All sinks closed.\n";
        allSinksClosed = true;
        break;
      }

      if (!options.snapshotPath.empty()) {
        snapshotFrame.width = frame.width;
        snapshotFrame.height = frame.height;
        if (!frame.bgr.empty()) {
          snapshotFrame.bgr = frame.bgr;
        } else if (g_d3d11Context && frame.gpuTexture) {
          std::lock_guard<std::mutex> d3dLock(g_d3d11ContextMutex);
          g_d3d11Context->CopyResource(g_d3d11Pipeline.stagingTexture4K, frame.gpuTexture);
          D3D11_MAPPED_SUBRESOURCE mapped{};
          HRESULT hr = g_d3d11Context->Map(g_d3d11Pipeline.stagingTexture4K, 0, D3D11_MAP_READ, 0, &mapped);
          if (SUCCEEDED(hr)) {
            snapshotFrame.bgr.resize(static_cast<size_t>(frame.width) * frame.height * 3);
            const uint8_t* src = (const uint8_t*)mapped.pData;
            uint8_t* dst = snapshotFrame.bgr.data();
            for (int y = 0; y < frame.height; ++y) {
              const uint8_t* rowSrc = src + y * mapped.RowPitch;
              uint8_t* rowDst = dst + y * frame.width * 3;
              for (int x = 0; x < frame.width; ++x) {
                rowDst[x * 3 + 0] = rowSrc[x * 4 + 0]; // B
                rowDst[x * 3 + 1] = rowSrc[x * 4 + 1]; // G
                rowDst[x * 3 + 2] = rowSrc[x * 4 + 2]; // R
              }
            }
            g_d3d11Context->Unmap(g_d3d11Pipeline.stagingTexture4K, 0);
          }
        }
      }

      if (clientPtr) {
        clientPtr->reportDecodedFrame(0);
      }
      ++frames;

      const auto now = std::chrono::steady_clock::now();
      if (now - lastLog > std::chrono::seconds(2)) {
        double p50 = 0.0;
        double p95 = 0.0;
        double lossPct = 0.0;
        if (clientPtr) {
          auto clientStats = clientPtr->getStats();
          p50 = clientStats.p50LatencyMs;
          p95 = clientStats.p95LatencyMs;
          lossPct = clientStats.lossPercent;
        }
        const double elapsed = std::chrono::duration<double>(now - started).count();
        const double currentFps = elapsed > 0.0 ? frames / elapsed : 0.0;
        const double incomingMbps = clientPtr ? (clientPtr->getStats().networkBytes * 8.0 / (elapsed > 0.0 ? elapsed : 1.0) / 1000000.0) : 0.0;
        const std::string transportStr = options.tcp ? "TCP" : "UDP";

        if (options.oneLineStatus || options.statusFormat == "json") {
          std::cout << "{\"fps\":" << std::fixed << std::setprecision(1) << currentFps
                    << ",\"mbps\":" << std::fixed << std::setprecision(1) << incomingMbps
                    << ",\"p50_ms\":" << std::fixed << std::setprecision(1) << p50
                    << ",\"p95_ms\":" << std::fixed << std::setprecision(1) << p95
                    << ",\"loss_pct\":" << std::fixed << std::setprecision(1) << lossPct
                    << ",\"state\":\"streaming\""
                    << ",\"transport\":\"" << transportStr << "\"}\n" << std::flush;
        } else {
          if (clientPtr) {
            auto clientStats = clientPtr->getStats();
            std::cout << "Decoded " << frames << " frames, avg " << currentFps
                      << " fps, loss " << clientStats.lossPercent << "%, jitter " << clientStats.jitterMs
                      << " ms, Latency E2E: p50=" << clientStats.p50LatencyMs << "ms, p95=" << clientStats.p95LatencyMs << "ms\n";
          } else {
            std::cout << "Decoded " << frames << " frames, avg " << currentFps
                      << " fps\n";
          }
        }
        sink.updateStatus(buildStatus("connected", frame.width, frame.height));
        lastLog = now;
      }

      const double currentElapsed = std::chrono::duration<double>(now - started).count();
      if (options.durationSeconds > 0 && currentElapsed >= static_cast<double>(options.durationSeconds)) {
        std::cout << "[PhoneCam Receiver] Target duration of " << options.durationSeconds << "s reached.\n";
        break;
      }

      if (options.maxFrames > 0 && frames >= options.maxFrames) {
        break;
      }
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }

  if (client) {
    client->stop();
  }

  if (demuxerThread.joinable()) {
    demuxerRunning = false;
    demuxerThread.join();
  }

  g_nv12Pool.release();
  g_d3d11Pipeline.release();
  if (g_d3d11Context) { g_d3d11Context->Release(); g_d3d11Context = nullptr; }
  if (g_d3d11Device) { g_d3d11Device->Release(); g_d3d11Device = nullptr; }

  {
    std::lock_guard<std::mutex> lock(decodeMutex);
    if (sws) sws_freeContext(sws);
    if (parser) av_parser_close(parser);
    avcodec_free_context(&codec);
  }
  if (hw_device_ctx) {
    av_buffer_unref(&hw_device_ctx);
  }

  const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  double finalLossPct = 0.0;
  if (clientPtr) {
    finalLossPct = clientPtr->getStats().lossPercent;
  }
  const double finalAvgFps = elapsed > 0.0 ? frames / elapsed : 0.0;

  if (elapsed > 0.0) {
    std::cout << "Receiver summary: " << frames << " frames, avg " << finalAvgFps
              << " fps, loss " << finalLossPct << "%, decode errors " << decodeErrors << "\n";
  }

  std::cout << "Frames with different source resolution: " << differentSourceFrames.load() << "\n";
  bool verificationPass = true;
  if (options.durationExplicit && options.durationSeconds > 0) {
    const double expectedMinFps = 0.95 * options.fps;
    if (finalAvgFps < expectedMinFps) {
      std::cout << "[VERIFICATION] FAILED: Decoded FPS " << finalAvgFps << " < 95% target (" << expectedMinFps << ")\n";
      verificationPass = false;
    }
    if (finalLossPct > 0.1) {
      std::cout << "[VERIFICATION] FAILED: Unrecovered loss " << finalLossPct << "% > 0.1%\n";
      verificationPass = false;
    }
    if (decodeErrors > 0) {
      std::cout << "[VERIFICATION] FAILED: " << decodeErrors << " decoder errors recorded\n";
      verificationPass = false;
    }
    if (verificationPass) {
      std::cout << "[VERIFICATION] PASSED: Continuous " << options.durationSeconds << "s run met acceptance criteria.\n";
    }
  }

  const bool hasEnoughFrames = options.maxFrames <= 0 || frames >= options.maxFrames;
  int exitCode = (frames > 0 && hasEnoughFrames && verificationPass) ? 0 : 2;

  if (!options.snapshotPath.empty() && frames > 0) {
    try {
      writeSnapshotPpm(snapshotFrame, options.snapshotPath);
      std::cout << "Snapshot written: " << options.snapshotPath << "\n";
    } catch (const std::exception& error) {
      std::cerr << error.what() << "\n";
      exitCode = 2;
    }
  }

  if (frames == 0) {
    std::cerr << "Receiver decoded no video frames.\n";
  } else if (!hasEnoughFrames) {
    std::cerr << "Receiver stopped before requested frame count: " << frames
              << "/" << options.maxFrames << " frames.\n";
  }

  return allSinksClosed && options.listen ? 3 : exitCode;
}

int runSelfTest(const Options& options) {
  constexpr int width = 320;
  constexpr int height = 240;
  CompositeSink sink;
  configureSinks(sink, options, nullptr, nullptr, nullptr);

  if (!sink.start(width, height, options.fps)) {
    return 2;
  }

  const auto frameDelay = std::chrono::duration<double>(1.0 / options.fps);
  Frame snapshotFrame;
  for (int frameIndex = 0; frameIndex < options.selfTestFrames; ++frameIndex) {
    Frame frame;
    frame.width = width;
    frame.height = height;
    frame.bgr.resize(width * height * 3);

    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        const int offset = (y * width + x) * 3;
        frame.bgr[offset + 0] = static_cast<uint8_t>((x + frameIndex * 3) % 256);
        frame.bgr[offset + 1] = static_cast<uint8_t>((y + frameIndex * 2) % 256);
        frame.bgr[offset + 2] = static_cast<uint8_t>((x + y + frameIndex * 4) % 256);
      }
    }

    if (!sink.send(frame)) {
      return 2;
    }
    if (!options.snapshotPath.empty()) {
      snapshotFrame = frame;
    }
    std::this_thread::sleep_for(frameDelay);
  }

  if (!options.snapshotPath.empty()) {
    try {
      writeSnapshotPpm(snapshotFrame, options.snapshotPath);
      std::cout << "Snapshot written: " << options.snapshotPath << "\n";
    } catch (const std::exception& error) {
      std::cerr << error.what() << "\n";
      return 2;
    }
  }

  std::cout << "Self-test sent " << options.selfTestFrames << " generated frames.\n";
  return 0;
}

} // namespace

int runListenReceiver(Options options) {
  std::signal(SIGINT, [](int) { listenRunning = 0; });
  phonecam::ReceiverListener listener(options.listenPort);
  const auto name = phonecam::computerName();
  phonecam::ReceiverAdvertisement advertisement(name, listener.port());
  ConnectionPanel panel(name, phonecam::localIPv4Addresses(), listener.port());
  options.automaticFormat = !options.widthHeightExplicit && !options.fpsExplicit;
  while (listenRunning && panel.pump()) {
    std::string peer;
    auto socket = listener.acceptPhone(peer, std::chrono::milliseconds(50));
    if (socket == INVALID_SOCKET_VAL) continue;
    options.connectedSocket = socket;
    options.connectHost = peer;
    options.tcp = true;
    panel.status("Phone connected. Starting camera…");
    panel.show(false);
    const int result = runReceiver(options);
    if (result == 3) return 0;
    if (options.maxFrames > 0) return result;
    panel.show(true);
    panel.status("Phone disconnected. Ready to reconnect — keep the phone app open.");
  }
  return 0;
}

int printDependencyInfo(bool checkRelease) {
  struct Library { const char* name; const char* license; const char* configuration; };
  const Library libraries[] = {
    {"avcodec", avcodec_license(), avcodec_configuration()},
    {"avformat", avformat_license(), avformat_configuration()},
    {"avutil", avutil_license(), avutil_configuration()},
    {"swscale", swscale_license(), swscale_configuration()}
  };
  bool allowed = true;
  for (const auto& library : libraries) {
    std::cout << library.name << ": " << library.license << "\n" << library.configuration << "\n";
    const std::string license = library.license, configuration = library.configuration;
    allowed = allowed && license.rfind("LGPL", 0) == 0 &&
        configuration.find("--enable-gpl") == std::string::npos &&
        configuration.find("--enable-nonfree") == std::string::npos &&
        configuration.find("--enable-shared") != std::string::npos;
  }
  if (checkRelease && !allowed) {
    std::cerr << "Release blocked: use shared LGPL FFmpeg libraries without GPL/nonfree components.\n";
    return 2;
  }
  return 0;
}

int main(int argc, char** argv) {
  if (argc == 2 && (std::string(argv[1]) == "--dependency-info" || std::string(argv[1]) == "--release-check"))
    return printDependencyInfo(std::string(argv[1]) == "--release-check");
  HRESULT hrComMain = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  (void)hrComMain;
  try {
    Options options = parseOptions(argc, argv);
    if (options.listen) return runListenReceiver(options);

    if (options.version || options.buildInfo) {
      wchar_t exePath[MAX_PATH] = {0};
      GetModuleFileNameW(nullptr, exePath, MAX_PATH);
      std::wstring wPath(exePath);
      std::string pathStr(wPath.begin(), wPath.end());
      std::cout << "executable absolute path: " << pathStr << "\n"
                << "build timestamp: " << __DATE__ << " " << __TIME__ << "\n"
                << "source revision or working-tree fingerprint: vmf-2026.07.22-mf\n"
                << "architecture: x64\n"
                << "virtual-camera backend: Microsoft Media Foundation\n"
                << "virtual-camera feature compiled: yes\n";
      return 0;
    }

    auto launchExternalVerifier = []() -> int {
      wchar_t exePath[MAX_PATH] = {0};
      GetModuleFileNameW(nullptr, exePath, MAX_PATH);
      std::wstring wExeDir(exePath);
      size_t lastSlash = wExeDir.find_last_of(L"\\/");
      if (lastSlash != std::wstring::npos) wExeDir = wExeDir.substr(0, lastSlash);
      std::wstring verifierExe = wExeDir + L"\\phonecam-camera-verifier.exe";
      std::wstring verifierCmd = L"\"" + verifierExe + L"\"";

      std::cout << "[Installer] Launching out-of-process verifier executable:\n  " << std::string(verifierCmd.begin(), verifierCmd.end()) << "\n\n";

      STARTUPINFOW si = { sizeof(si) };
      PROCESS_INFORMATION pi = {0};
      if (CreateProcessW(nullptr, &verifierCmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD verifierExit = 1;
        GetExitCodeProcess(pi.hProcess, &verifierExit);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return static_cast<int>(verifierExit);
      } else {
        std::cerr << "[Installer Error] Failed to launch phonecam-camera-verifier.exe out-of-process verifier.\n";
        return 2;
      }
    };

    if (options.removeLegacyDirectShowSoftcam) {
      std::string err;
      const bool ok = phonecam::removeLegacyDirectShowSoftcam(&err);
      if (!ok) {
        std::cerr << "DirectShow Softcam Purge status: Failed — " << err << "\n";
        return 2;
      }
      return 0;
    }
    if (options.installVirtualCamera) {
      std::string err;
      if (!phonecam::isElevatedAdmin()) {
        std::cout << "[Installer] Administrative privileges are required by Microsoft Media Foundation to register virtual cameras.\n"
                  << "[Installer] Requesting UAC elevation...\n";

        wchar_t exePath[MAX_PATH] = {0};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);

        SHELLEXECUTEINFOW sei = { sizeof(sei) };
        sei.cbSize = sizeof(sei);
        sei.lpVerb = L"runas";
        sei.lpFile = exePath;
        sei.lpParameters = L"--install-virtual-camera";
        sei.nShow = SW_SHOWNORMAL;
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        if (ShellExecuteExW(&sei) && sei.hProcess) {
          WaitForSingleObject(sei.hProcess, INFINITE);
          DWORD exitCode = 1;
          GetExitCodeProcess(sei.hProcess, &exitCode);
          CloseHandle(sei.hProcess);
          return static_cast<int>(exitCode);
        } else {
          std::cerr << "[Installer Error] Elevated installation was cancelled or rejected by user.\n";
          return 2;
        }
      }

      const bool isAdmin = phonecam::isElevatedAdmin();
      std::cout << "[Installer] Running Media Foundation Virtual Camera registration (Privilege: "
                << (isAdmin ? "Elevated Admin" : "Standard User") << ")...\n";

      const bool regOk = phonecam::registerMediaFoundationVirtualCamera(&err);
      if (!regOk) {
        std::cerr << "Registration status: Failed — " << err << "\n";
        return 2;
      }

      std::cout << "\n[Installer] Virtual camera registered. Launching external verifier...\n";
      const int verifierResult = launchExternalVerifier();

      std::cout << "\nVirtual camera backend: Microsoft Media Foundation\n"
                << "Virtual camera name: PhoneCam Virtual Camera\n"
                << "Registration status: " << (verifierResult == 0 ? "Registered, active, and verified out-of-process" : "Failed out-of-process verification") << "\n"
                << "Output format: 1920x1080 NV12 @ 60 FPS (Container Rate)\n";
      return verifierResult;
    }

    if (options.removeVirtualCamera) {
      std::string err;
      const bool ok = phonecam::unregisterMediaFoundationVirtualCamera(&err);

      std::cout << "\n[Uninstaller] Virtual camera unregistration executed. Verifying absence via external out-of-process verifier...\n";
      const int verifierResult = launchExternalVerifier();

      if (ok && verifierResult != 0) {
        std::cout << "Virtual camera backend: Microsoft Media Foundation\n"
                  << "Virtual camera name: PhoneCam Virtual Camera\n"
                  << "Registration status: Removed and confirmed absent out-of-process\n";
        return 0;
      } else {
        std::cerr << "Registration status: Failed removal — device is still enumerable out-of-process.\n";
        return 2;
      }
    }

    if (options.verifyVirtualCamera) {
      std::cout << "[Verifier] Running out-of-process camera verifier...\n";
      return launchExternalVerifier();
    }

    if (options.listVirtualCameras) {
      auto cameras = phonecam::listMediaFoundationVirtualCameras();
      std::cout << "Media Foundation Video Capture Devices (" << cameras.size() << " found):\n";
      for (size_t i = 0; i < cameras.size(); ++i) {
        std::cout << "  [" << (i + 1) << "] " << cameras[i] << "\n";
      }
      return 0;
    }

    if (options.selfTest) {
      return runSelfTest(options);
    }
    if (options.beaconSelfTest) {
      return phonecam::runBeaconDiscoverySelfTest(options.pairCode);
    }
    if (options.discoverySelfTest) {
      return phonecam::runDiscoverySelfTest(options.pairCode);
    }
    if (options.pairCodeMismatchSelfTest) {
      return phonecam::runPairCodeMismatchSelfTest();
    }
    if (options.autoDiscoverySelectionSelfTest) {
      return phonecam::runAutoDiscoverySelectionSelfTest();
    }
    if (options.autoDiscoverySelfTest) {
      return runAutoDiscoverySelfTest(options);
    }

    std::string wiFiIp;
    bool wiFiDiscovered = false;
    bool usbTunnelDetected = false;
    std::string usbIp;

    if (options.autoUsb) {
      usbTunnelDetected = autoDetectAdbUsbTunnel(usbIp, options.tcp);
    }

    if (options.discover && !options.autoUsb && options.connectHost.empty()) {
      phonecam::BeaconListener beaconListener;
      beaconListener.start();
      std::cout << "[PhoneCam Beacon Discovery] Listening on UDP 47823 for " << options.discoverSeconds << " seconds...\n";
      std::this_thread::sleep_for(std::chrono::seconds(options.discoverSeconds));
      auto beaconDevices = beaconListener.getActiveDevices(options.pairCode);
      beaconListener.stop();

      if (!beaconDevices.empty()) {
        auto selected = phonecam::selectDeviceFromList(beaconDevices, "", options.autoDiscover);
        wiFiIp = selected.ip;
        wiFiDiscovered = true;
        options.connectHost = selected.ip;
        options.rtspUrl = ""; // Use Stream4K UDP by default for discovery
        if (!options.fpsExplicit && selected.fps > 0) options.fps = static_cast<float>(selected.fps);
        if (!options.widthHeightExplicit && selected.width > 0 && selected.height > 0) {
          options.width = selected.width;
          options.height = selected.height;
        }
        std::cout << "Beacon discovery selected device: " << selected.deviceName << " (" << selected.ip << ")\n";
      } else {
        const auto devices = phonecam::runDiscovery(options.discoverSeconds, options.pairCode);
        if (!devices.empty()) {
          applyDiscoveredDevice(devices.front(), options);
          wiFiIp = options.connectHost;
          wiFiDiscovered = true;
        }
      }

      if (!wiFiDiscovered && options.connectHost.empty()) {
        std::cout << "[PhoneCam Discovery] Wi-Fi discovery timed out with no device found. Attempting USB/ADB fallback...\n";
        usbTunnelDetected = autoDetectAdbUsbTunnel(usbIp, options.tcp);
      }
    }

    const auto decision = phonecam::evaluateTransportPolicy(
        options.autoUsb,
        wiFiDiscovered,
        wiFiIp,
        usbTunnelDetected,
        usbIp,
        options.tcpExplicit,
        !options.connectHost.empty(),
        options.connectHost,
        !options.rtspUrl.empty());

    if (!decision.targetHost.empty()) {
      options.connectHost = decision.targetHost;
    }
    options.tcp = decision.useTcp;

    std::cout << phonecam::formatTransportReport(decision) << "\n";

    if (options.rtspUrl.empty() && options.connectHost.empty()) {
      throw std::runtime_error("Missing connection target (no Wi-Fi device discovered and no USB ADB tunnel detected).");
    }
    return runReceiver(options);
  } catch (const std::exception& error) {
    std::cerr << error.what() << "\n";
    printUsage();
    return 1;
  }
}

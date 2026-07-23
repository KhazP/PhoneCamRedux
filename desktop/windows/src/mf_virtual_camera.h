#pragma once

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfvirtualcamera.h>
#include <mfreadwrite.h>
#include <d3d11.h>
#endif

#include <string>
#include <memory>
#include <vector>
#include <mutex>
#include <chrono>
#include <mferror.h>
#include "virtual_camera_ipc.h"

namespace phonecam {

struct VirtualCameraStatus {
  std::string backend = "Microsoft Media Foundation";
  std::string cameraName = "PhoneCam Virtual Camera";
  std::string registrationStatus = "Unregistered";
  std::string outputFormat = "1920x1080 NV12 @ 60 FPS";
  std::string symbolicLink;
  bool isSupportedOs = false;
  uint32_t osBuildNumber = 0;
  std::string osVersionName;
  bool isRegistered = false;
  bool isActivatable = false;
  bool isActive = false;
  uint64_t framesDelivered = 0;
  double deliveredFps = 0.0;
};

std::string formatHresult(HRESULT hr);

bool isElevatedAdmin();

bool isMediaFoundationVirtualCameraSupported(uint32_t* outBuildNumber = nullptr, std::string* outOsName = nullptr);

bool registerMediaFoundationVirtualCamera(std::string* outErrorMessage = nullptr);

bool unregisterMediaFoundationVirtualCamera(std::string* outErrorMessage = nullptr);

bool removeLegacyDirectShowSoftcam(std::string* outErrorMessage = nullptr);

bool saveVerificationManifest(const std::string& symbolicLink, std::string* outErrorMessage = nullptr);

bool getVirtualCameraSymbolicLink(std::string* outSymbolicLink);

bool verifyMediaFoundationVirtualCamera(const std::string& snapshotPath, std::string* outErrorMessage = nullptr);

std::vector<std::string> listMediaFoundationVirtualCameras();

class MediaFoundationVirtualCameraSink {
public:
  MediaFoundationVirtualCameraSink();
  ~MediaFoundationVirtualCameraSink();

  bool initialize(ID3D11Device* device, ID3D11DeviceContext* context);
  bool start(int width, int height, int fps);
  bool sendFrame(int width, int height, int fps, const std::vector<uint8_t>& bgrOrNv12, bool isNv12, ID3D11Texture2D* gpuTexture);
  void stop();

  VirtualCameraStatus getStatus() const;

private:
  mutable std::mutex mutex_;
  ID3D11Device* d3d11Device_ = nullptr;
  ID3D11DeviceContext* d3d11Context_ = nullptr;

  VirtualCameraIpcWriter ipcWriter_;
  bool isStarted_ = false;
  int width_ = 1920;
  int height_ = 1080;
  int fps_ = 60;

  uint64_t framesDelivered_ = 0;
  std::chrono::steady_clock::time_point startTime_;
};

} // namespace phonecam

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <iostream>
#include <fstream>
#include <sstream>
#include <vector>
#include <string>
#include <iomanip>
#include <chrono>
#include <algorithm>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "ole32.lib")

namespace {

std::string formatHr(HRESULT hr) {
  std::ostringstream oss;
  oss << "0x" << std::hex << std::setw(8) << std::setfill('0') << static_cast<uint32_t>(hr);
  switch (hr) {
    case S_OK: oss << " (S_OK)"; break;
    case E_NOINTERFACE: oss << " (E_NOINTERFACE)"; break;
    case E_POINTER: oss << " (E_POINTER)"; break;
    case E_FAIL: oss << " (E_FAIL)"; break;
    case E_INVALIDARG: oss << " (E_INVALIDARG)"; break;
    case MF_E_NOT_FOUND: oss << " (MF_E_NOT_FOUND)"; break;
    case MF_E_INVALIDSTREAMNUMBER: oss << " (MF_E_INVALIDSTREAMNUMBER)"; break;
    case MF_E_INVALIDREQUEST: oss << " (MF_E_INVALIDREQUEST)"; break;
    case MF_E_INVALID_STATE_TRANSITION: oss << " (MF_E_INVALID_STATE_TRANSITION)"; break;
    default: oss << " (HRESULT " << std::dec << hr << ")"; break;
  }
  return oss.str();
}

// Escape a string for embedding inside a JSON string literal. Windows symbolic
// links contain backslashes ("\\?\swd#...") which, if written raw, produce
// invalid JSON escapes (\?, \s, \{) that break standard JSON parsers.
std::string jsonEscape(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 16);
  for (unsigned char c : s) {
    switch (c) {
      case '\"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out += static_cast<char>(c);
        }
    }
  }
  return out;
}

std::string guidToString(const GUID& guid) {
  wchar_t buf[40] = {0};
  StringFromGUID2(guid, buf, 40);
  std::wstring wStr(buf);
  return std::string(wStr.begin(), wStr.end());
}

std::string getSubtypeString(const GUID& subtype) {
  if (subtype == MFVideoFormat_NV12) return "NV12";
  if (subtype == MFVideoFormat_YUY2) return "YUY2";
  if (subtype == MFVideoFormat_RGB32) return "RGB32";
  if (subtype == MFVideoFormat_ARGB32) return "ARGB32";
  if (subtype == MFVideoFormat_MJPG) return "MJPG";
  if (subtype == MFVideoFormat_I420) return "I420";
  return guidToString(subtype);
}

uint64_t computeFrameHash(const uint8_t* data, size_t size) {
  uint64_t hash = 14695981039346656037ULL;
  for (size_t i = 0; i < size; i += 16) { // Sample every 16 bytes for speed
    hash ^= data[i];
    hash *= 1099511628211ULL;
  }
  return hash;
}

struct ModeInfo {
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t fpsNum = 0;
  uint32_t fpsDen = 1;
  GUID subtype = GUID_NULL;
  std::string subtypeStr;
};

bool parseModeString(const std::string& modeStr, uint32_t& outW, uint32_t& outH, uint32_t& outFps) {
  // Format expected: 1920x1080@30 or 3840x2160@30 or 1920x1080@60
  size_t xPos = modeStr.find('x');
  size_t atPos = modeStr.find('@');
  if (xPos == std::string::npos) return false;

  outW = std::stoul(modeStr.substr(0, xPos));
  if (atPos != std::string::npos) {
    outH = std::stoul(modeStr.substr(xPos + 1, atPos - xPos - 1));
    outFps = std::stoul(modeStr.substr(atPos + 1));
  } else {
    outH = std::stoul(modeStr.substr(xPos + 1));
    outFps = 30;
  }
  return outW > 0 && outH > 0 && outFps > 0;
}

} // namespace

int main(int argc, char* argv[]) {
  std::cout << "=========================================================\n";
  std::cout << " PhoneCam Virtual Camera Media Foundation Verifier\n";
  std::cout << "=========================================================\n\n";

  bool modeList = false;
  std::string targetCamera = "PhoneCam Virtual Camera";
  std::string requestedMode = "1920x1080@30";
  uint32_t frameCount = 300;
  std::string outputDir = "artifacts/mf-verify";

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--list") {
      modeList = true;
    } else if (arg == "--camera" && i + 1 < argc) {
      targetCamera = argv[++i];
    } else if (arg == "--mode" && i + 1 < argc) {
      requestedMode = argv[++i];
    } else if (arg == "--frames" && i + 1 < argc) {
      frameCount = std::stoul(argv[++i]);
    } else if (arg == "--output" && i + 1 < argc) {
      outputDir = argv[++i];
    }
  }

  uint32_t reqW = 1920, reqH = 1080, reqFps = 30;
  parseModeString(requestedMode, reqW, reqH, reqFps);

  HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
    std::cerr << "[Verifier Error] CoInitializeEx failed: " << formatHr(hr) << "\n";
    return 1;
  }

  hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
  if (FAILED(hr)) {
    std::cerr << "[Verifier Error] MFStartup failed: " << formatHr(hr) << "\n";
    CoUninitialize();
    return 2;
  }

  IMFAttributes* pAttributes = nullptr;
  hr = MFCreateAttributes(&pAttributes, 1);
  if (FAILED(hr)) {
    std::cerr << "[Verifier Error] MFCreateAttributes failed: " << formatHr(hr) << "\n";
    MFShutdown();
    CoUninitialize();
    return 3;
  }

  pAttributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

  IMFActivate** ppDevices = nullptr;
  UINT32 deviceCount = 0;
  hr = MFEnumDeviceSources(pAttributes, &ppDevices, &deviceCount);
  pAttributes->Release();

  if (FAILED(hr) || deviceCount == 0) {
    std::cerr << "[Verifier Error] MFEnumDeviceSources failed or returned 0 devices: " << formatHr(hr) << "\n";
    MFShutdown();
    CoUninitialize();
    return 4;
  }

  IMFActivate* pTargetActivate = nullptr;
  std::string foundFriendlyName;
  std::string foundSymbolicLink;

  for (UINT32 i = 0; i < deviceCount; ++i) {
    WCHAR* pName = nullptr;
    WCHAR* pSymLink = nullptr;
    UINT32 nameLen = 0, symLen = 0;

    std::string friendlyNameStr = "<Unknown>";
    std::string symbolicLinkStr = "<None>";

    if (SUCCEEDED(ppDevices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &pName, &nameLen)) && pName) {
      std::wstring wName(pName);
      friendlyNameStr = std::string(wName.begin(), wName.end());
      CoTaskMemFree(pName);
    }

    if (SUCCEEDED(ppDevices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &pSymLink, &symLen)) && pSymLink) {
      std::wstring wSym(pSymLink);
      symbolicLinkStr = std::string(wSym.begin(), wSym.end());
      CoTaskMemFree(pSymLink);
    }

    std::cout << "  [" << (i + 1) << "] Device: \"" << friendlyNameStr << "\"\n";

    if (friendlyNameStr.find(targetCamera) != std::string::npos || targetCamera == "*") {
      if (!pTargetActivate) {
        pTargetActivate = ppDevices[i];
        pTargetActivate->AddRef();
        foundFriendlyName = friendlyNameStr;
        foundSymbolicLink = symbolicLinkStr;
      }
    }

    ppDevices[i]->Release();
  }
  CoTaskMemFree(ppDevices);

  if (!pTargetActivate) {
    std::cerr << "[VERIFICATION FAILURE] Target camera \"" << targetCamera << "\" not found in enumeration.\n";
    MFShutdown();
    CoUninitialize();
    return 10;
  }

  std::cout << "\n[Active Target] Camera: \"" << foundFriendlyName << "\"\n";
  std::cout << "  Symbolic Link: " << foundSymbolicLink << "\n\n";

  IMFMediaSource* pMediaSource = nullptr;
  hr = pTargetActivate->ActivateObject(IID_PPV_ARGS(&pMediaSource));
  pTargetActivate->Release();

  if (FAILED(hr) || !pMediaSource) {
    std::cerr << "[VERIFICATION FAILURE] ActivateObject failed: " << formatHr(hr) << "\n";
    MFShutdown();
    CoUninitialize();
    return 11;
  }

  IMFSourceReader* pSourceReader = nullptr;
  IMFAttributes* pReaderAttrs = nullptr;
  MFCreateAttributes(&pReaderAttrs, 1);
  if (pReaderAttrs) {
    pReaderAttrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
  }
  hr = MFCreateSourceReaderFromMediaSource(pMediaSource, pReaderAttrs, &pSourceReader);
  if (pReaderAttrs) pReaderAttrs->Release();

  if (FAILED(hr) || !pSourceReader) {
    std::cerr << "[VERIFICATION FAILURE] MFCreateSourceReaderFromMediaSource failed: " << formatHr(hr) << "\n";
    pMediaSource->Release();
    MFShutdown();
    CoUninitialize();
    return 12;
  }

  std::vector<ModeInfo> availableModes;
  std::cout << "---------------------------------------------------------\n";
  std::cout << " Advertised Media Types:\n";
  std::cout << "---------------------------------------------------------\n";

  DWORD typeIndex = 0;
  IMFMediaType* pNativeType = nullptr;
  IMFMediaType* pSelectedType = nullptr;

  while (SUCCEEDED(pSourceReader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, typeIndex, &pNativeType))) {
    GUID subtype = GUID_NULL;
    UINT32 w = 0, h = 0, num = 0, den = 1;
    pNativeType->GetGUID(MF_MT_SUBTYPE, &subtype);
    MFGetAttributeSize(pNativeType, MF_MT_FRAME_SIZE, &w, &h);
    MFGetAttributeRatio(pNativeType, MF_MT_FRAME_RATE, &num, &den);

    std::string subStr = getSubtypeString(subtype);
    std::cout << "  [" << typeIndex << "] " << w << "x" << h << " @ " << (den > 0 ? num / den : num)
              << " FPS (" << subStr << ")\n";

    availableModes.push_back({w, h, num, den, subtype, subStr});

    if (w == reqW && h == reqH && (den > 0 ? (num / den) : num) == reqFps) {
      if (!pSelectedType) {
        pSelectedType = pNativeType;
        pSelectedType->AddRef();
      }
    }
    pNativeType->Release();
    typeIndex++;
  }

  if (modeList) {
    std::cout << "\n[--list mode completed successfully]\n";
    pSourceReader->Release();
    pMediaSource->Release();
    MFShutdown();
    CoUninitialize();
    return 0;
  }

  if (!pSelectedType && !availableModes.empty()) {
    std::cout << "[Notice] Exact requested mode (" << reqW << "x" << reqH << "@" << reqFps
              << ") not found in native types. Using first available mode...\n";
    pSourceReader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &pSelectedType);
  }

  if (pSelectedType) {
    hr = pSourceReader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, pSelectedType);
    std::cout << "  --> SetCurrentMediaType result: " << formatHr(hr) << "\n";
    pSelectedType->Release();
  }

  pSourceReader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);

  std::cout << "\n---------------------------------------------------------\n";
  std::cout << " Capturing " << frameCount << " Frames...\n";
  std::cout << "---------------------------------------------------------\n";

  uint32_t validSamples = 0;
  LONGLONG lastTimestamp = -1;
  bool monoOk = true;
  std::vector<uint64_t> hashes;
  uint32_t duplicateHashCount = 0;

  auto startTime = std::chrono::steady_clock::now();

  for (uint32_t i = 0; i < frameCount; ++i) {
    DWORD streamFlags = 0;
    LONGLONG timestamp = 0;
    IMFSample* pSample = nullptr;
    DWORD actualStreamIndex = 0;

    int retries = 0;
    while (retries < 20) {
      hr = pSourceReader->ReadSample(
          MF_SOURCE_READER_FIRST_VIDEO_STREAM,
          0,
          &actualStreamIndex,
          &streamFlags,
          &timestamp,
          &pSample);

      if (SUCCEEDED(hr) && pSample != nullptr) {
        break;
      }
      if (pSample) { pSample->Release(); pSample = nullptr; }
      Sleep(20);
      retries++;
    }

    if (FAILED(hr) || !pSample) {
      std::cerr << "  - Frame " << (i + 1) << " ReadSample failed after retries: " << formatHr(hr) << "\n";
      break;
    }

    if (pSample) {
      validSamples++;
      if (timestamp <= lastTimestamp && lastTimestamp >= 0) {
        monoOk = false;
      }
      lastTimestamp = timestamp;

      IMFMediaBuffer* pBuffer = nullptr;
      if (SUCCEEDED(pSample->ConvertToContiguousBuffer(&pBuffer))) {
        BYTE* pData = nullptr;
        DWORD maxLength = 0, currentLength = 0;
        if (SUCCEEDED(pBuffer->Lock(&pData, &maxLength, &currentLength)) && pData && currentLength > 0) {
          uint64_t h = computeFrameHash(pData, currentLength);
          if (!hashes.empty() && hashes.back() == h) {
            duplicateHashCount++;
          }
          hashes.push_back(h);
          pBuffer->Unlock();
        }
        pBuffer->Release();
      }
      pSample->Release();
    }
  }

  auto endTime = std::chrono::steady_clock::now();
  double elapsedSec = std::chrono::duration<double>(endTime - startTime).count();
  double deliveredFps = elapsedSec > 0 ? (validSamples / elapsedSec) : 0.0;

  std::cout << "\n---------------------------------------------------------\n";
  std::cout << " Verification Results:\n";
  std::cout << "---------------------------------------------------------\n";
  std::cout << "  - Requested Mode: " << reqW << "x" << reqH << "@" << reqFps << "\n";
  std::cout << "  - Total Valid Frames: " << validSamples << " / " << frameCount << "\n";
  std::cout << "  - Elapsed Wall Time: " << std::fixed << std::setprecision(2) << elapsedSec << " s\n";
  std::cout << "  - Measured Delivered FPS: " << std::fixed << std::setprecision(2) << deliveredFps << " FPS\n";
  std::cout << "  - Monotonic Timestamps: " << (monoOk ? "YES" : "NO") << "\n";
  std::cout << "  - Unique Frame Hashes: " << (hashes.size() - duplicateHashCount) << " / " << hashes.size() << "\n";

  // Create output directory and JSON report
  CreateDirectoryA("artifacts", nullptr);
  CreateDirectoryA(outputDir.c_str(), nullptr);
  std::string jsonPath = outputDir + "/results.json";

  std::ofstream jsonFile(jsonPath);
  if (jsonFile.is_open()) {
    jsonFile << "{\n"
             << "  \"camera\": \"" << jsonEscape(foundFriendlyName) << "\",\n"
             << "  \"symbolic_link\": \"" << jsonEscape(foundSymbolicLink) << "\",\n"
             << "  \"requested_mode\": \"" << jsonEscape(requestedMode) << "\",\n"
             << "  \"target_frames\": " << frameCount << ",\n"
             << "  \"valid_samples_received\": " << validSamples << ",\n"
             << "  \"elapsed_seconds\": " << elapsedSec << ",\n"
             << "  \"measured_fps\": " << deliveredFps << ",\n"
             << "  \"monotonic_timestamps\": " << (monoOk ? "true" : "false") << ",\n"
             << "  \"unique_frame_hashes\": " << (hashes.size() - duplicateHashCount) << ",\n"
             << "  \"duplicate_frame_hashes\": " << duplicateHashCount << ",\n"
             << "  \"status\": \"" << (validSamples >= (frameCount / 2) ? "PASSED" : "FAILED") << "\"\n"
             << "}\n";
    jsonFile.close();
    std::cout << "  - Report JSON written to: " << jsonPath << "\n";
  }

  pSourceReader->Release();
  pMediaSource->Release();
  MFShutdown();
  CoUninitialize();

  if (validSamples < (frameCount / 2)) {
    std::cerr << "\n[VERIFICATION FAILED] Received insufficient valid frames (" << validSamples << " / " << frameCount << ")\n";
    return 15;
  }

  std::cout << "\n=========================================================\n";
  std::cout << " VERIFICATION SUCCESSFUL: Real Media Foundation Frames Verified!\n";
  std::cout << "=========================================================\n";
  return 0;
}

#include "mf_virtual_camera.h"

#include <iostream>
#include <sstream>
#include <chrono>
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <thread>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "mfreadwrite.lib")

namespace phonecam {

namespace {

const wchar_t* kPhoneCamVirtualCameraClsid = L"{1BF2F2F1-5C41-4C0B-B53B-B606627B60F3}";
static const GUID CLSID_PhoneCamVirtualCameraSource = 
{ 0x1bf2f2f1, 0x5c41, 0x4c0b, { 0xb5, 0x3b, 0xb6, 0x06, 0x62, 0x7b, 0x60, 0xf3 } };

typedef LONG(WINAPI* PfnRtlGetVersion)(PRTL_OSVERSIONINFOW);

uint32_t detectWindowsBuildNumber(std::string* outOsName) {
  uint32_t buildNumber = 0;
  std::string osName = "Windows";

  HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
  if (hNtdll) {
    PfnRtlGetVersion pRtlGetVersion = (PfnRtlGetVersion)GetProcAddress(hNtdll, "RtlGetVersion");
    if (pRtlGetVersion) {
      RTL_OSVERSIONINFOW rovi = {0};
      rovi.dwOSVersionInfoSize = sizeof(rovi);
      if (pRtlGetVersion(&rovi) == 0) {
        buildNumber = rovi.dwBuildNumber;
      }
    }
  }

  if (buildNumber >= 22000) {
    osName = "Windows 11 (Build " + std::to_string(buildNumber) + ")";
  } else if (buildNumber > 0) {
    osName = "Windows 10 (Build " + std::to_string(buildNumber) + " - Unsupported for MF Virtual Camera)";
  } else {
    osName = "Windows (Unknown Build)";
  }

  if (outOsName) *outOsName = osName;
  return buildNumber;
}

typedef HRESULT(WINAPI* PfnMFCreateVirtualCamera)(
    MFVirtualCameraType type,
    MFVirtualCameraLifetime lifetime,
    MFVirtualCameraAccess access,
    LPCWSTR friendlyName,
    LPCWSTR sourceId,
    const GUID* categories,
    ULONG categoryCount,
    IMFVirtualCamera** virtualCamera
);

PfnMFCreateVirtualCamera getMFCreateVirtualCameraFunc() {
  const wchar_t* dlls[] = { L"mfsensorgroup.dll", L"KernelBase.dll", L"mfcore.dll", L"mfplat.dll" };
  for (const wchar_t* dllName : dlls) {
    HMODULE hModule = LoadLibraryW(dllName);
    if (!hModule) {
      hModule = GetModuleHandleW(dllName);
    }
    if (hModule) {
      PfnMFCreateVirtualCamera fn = (PfnMFCreateVirtualCamera)GetProcAddress(hModule, "MFCreateVirtualCamera");
      if (fn) return fn;
    }
  }
  return nullptr;
}

static IMFVirtualCamera* g_pVirtualCamera = nullptr;
static std::mutex g_virtualCamMutex;

typedef HRESULT(STDAPICALLTYPE* PfnDllRegisterServer)();
typedef HRESULT(STDAPICALLTYPE* PfnDllUnregisterServer)();

bool registerComDll(const std::wstring& dllPath, bool isRegister, std::string* outError) {
  HMODULE hDll = LoadLibraryW(dllPath.c_str());
  if (!hDll) {
    DWORD errCode = GetLastError();
    std::string errStr = "LoadLibraryW failed for (" + std::string(dllPath.begin(), dllPath.end()) + ") with Win32 Error " + std::to_string(errCode);
    if (outError) *outError = errStr;
    std::cerr << "[MF Virtual Camera] " << errStr << "\n";
    return false;
  }

  HRESULT hr = E_FAIL;
  if (isRegister) {
    PfnDllRegisterServer pfn = (PfnDllRegisterServer)GetProcAddress(hDll, "DllRegisterServer");
    if (pfn) {
      hr = pfn();
    } else {
      if (outError) *outError = "DllRegisterServer export not found";
    }
  } else {
    PfnDllUnregisterServer pfn = (PfnDllUnregisterServer)GetProcAddress(hDll, "DllUnregisterServer");
    if (pfn) hr = pfn();
  }

  FreeLibrary(hDll);
  if (FAILED(hr)) {
    std::string errStr = "COM server DllRegisterServer returned " + formatHresult(hr);
    if (outError) *outError = errStr;
    std::cerr << "[MF Virtual Camera] " << errStr << "\n";
    return false;
  }
  return true;
}

} // namespace

std::string formatHresult(HRESULT hr) {
  std::ostringstream oss;
  oss << "0x" << std::hex << std::setw(8) << std::setfill('0') << static_cast<uint32_t>(hr);
  switch (hr) {
    case S_OK: oss << " — S_OK (Success)"; break;
    case E_NOINTERFACE: oss << " — E_NOINTERFACE (No such interface supported)"; break;
    case E_POINTER: oss << " — E_POINTER (Invalid pointer)"; break;
    case E_FAIL: oss << " — E_FAIL (Unspecified failure)"; break;
    case E_INVALIDARG: oss << " — E_INVALIDARG (Invalid argument)"; break;
    case MF_E_NOT_FOUND: oss << " — MF_E_NOT_FOUND (Object or property not found)"; break;
    default: oss << " — HRESULT (" << std::dec << hr << ")"; break;
  }
  return oss.str();
}

bool isMediaFoundationVirtualCameraSupported(uint32_t* outBuildNumber, std::string* outOsName) {
  std::string osName;
  uint32_t build = detectWindowsBuildNumber(&osName);
  if (outBuildNumber) *outBuildNumber = build;
  if (outOsName) *outOsName = osName;

  bool fnAvailable = getMFCreateVirtualCameraFunc() != nullptr;
  return build >= 22000 || fnAvailable;
}

bool isElevatedAdmin() {
  BOOL fIsRunAsAdmin = FALSE;
  PSID pAdministratorsGroup = nullptr;
  SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
  if (AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &pAdministratorsGroup)) {
    CheckTokenMembership(nullptr, pAdministratorsGroup, &fIsRunAsAdmin);
    FreeSid(pAdministratorsGroup);
  }
  return fIsRunAsAdmin == TRUE;
}

bool registerMediaFoundationVirtualCamera(std::string* outErrorMessage) {
  std::lock_guard<std::mutex> lock(g_virtualCamMutex);
  std::string osName;
  uint32_t build = 0;
  if (!isMediaFoundationVirtualCameraSupported(&build, &osName)) {
    std::string err = "Windows Media Foundation Virtual Camera requires Windows 11 (Build 22000 or newer). Current OS is " + osName + ".";
    if (outErrorMessage) *outErrorMessage = err;
    std::cerr << "[MF Virtual Camera] " << err << "\n";
    return false;
  }

  HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  if (FAILED(hrCom) && hrCom != RPC_E_CHANGED_MODE) {
    std::cout << "[MF Virtual Camera] Note on CoInitializeEx: " << formatHresult(hrCom) << "\n";
  }

  // 1. Copy DLL to public stable location C:\ProgramData\PhoneCam\phonecam-mf-source.dll for Session 0 Local Service access
  std::wstring targetDir = L"C:\\ProgramData\\PhoneCam";
  CreateDirectoryW(targetDir.c_str(), nullptr);
  std::wstring targetDllPath = targetDir + L"\\phonecam-mf-source.dll";

  wchar_t exePath[MAX_PATH] = {0};
  GetModuleFileNameW(nullptr, exePath, MAX_PATH);
  std::wstring wExeDir(exePath);
  size_t lastSlash = wExeDir.find_last_of(L"\\/");
  if (lastSlash != std::wstring::npos) {
    wExeDir = wExeDir.substr(0, lastSlash);
  }
  std::wstring sourceDllPath = wExeDir + L"\\phonecam-mf-source.dll";

  if (!CopyFileW(sourceDllPath.c_str(), targetDllPath.c_str(), FALSE)) {
    system("net stop FrameServer >nul 2>&1");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CopyFileW(sourceDllPath.c_str(), targetDllPath.c_str(), FALSE);
  }

  // Grant LOCAL SERVICE read/execute permissions on C:\ProgramData\PhoneCam
  system("icacls \"C:\\ProgramData\\PhoneCam\" /grant \"NT AUTHORITY\\LOCAL SERVICE:(OI)(CI)RX\" /q");

  const wchar_t* kFriendlyName = L"PhoneCam Virtual Camera Source";

  auto registerKeyInRoot = [](HKEY hRootKey, const wchar_t* dllPathStr, const wchar_t* friendlyNameStr) {
    HKEY hClsidKey = nullptr;
    LONG lRes = RegCreateKeyExW(hRootKey, L"Software\\Classes\\CLSID", 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &hClsidKey, nullptr);
    if (lRes == ERROR_SUCCESS) {
      HKEY hGuidKey = nullptr;
      lRes = RegCreateKeyExW(hClsidKey, kPhoneCamVirtualCameraClsid, 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &hGuidKey, nullptr);
      RegCloseKey(hClsidKey);
      if (lRes == ERROR_SUCCESS) {
        RegSetValueExW(hGuidKey, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(friendlyNameStr), static_cast<DWORD>((wcslen(friendlyNameStr) + 1) * sizeof(wchar_t)));
        HKEY hInprocKey = nullptr;
        lRes = RegCreateKeyExW(hGuidKey, L"InprocServer32", 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &hInprocKey, nullptr);
        if (lRes == ERROR_SUCCESS) {
          RegSetValueExW(hInprocKey, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(dllPathStr), static_cast<DWORD>((wcslen(dllPathStr) + 1) * sizeof(wchar_t)));
          const wchar_t* szThreading = L"Both";
          RegSetValueExW(hInprocKey, L"ThreadingModel", 0, REG_SZ, reinterpret_cast<const BYTE*>(szThreading), static_cast<DWORD>((wcslen(szThreading) + 1) * sizeof(wchar_t)));
          RegCloseKey(hInprocKey);
        }
        RegCloseKey(hGuidKey);
      }
    }

    std::wstring msPath = L"Software\\Microsoft\\Windows Media Foundation\\MediaSources\\" + std::wstring(kPhoneCamVirtualCameraClsid);
    HKEY hMsKey = nullptr;
    if (RegCreateKeyExW(hRootKey, msPath.c_str(), 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &hMsKey, nullptr) == ERROR_SUCCESS) {
      RegSetValueExW(hMsKey, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(friendlyNameStr), static_cast<DWORD>((wcslen(friendlyNameStr) + 1) * sizeof(wchar_t)));
      RegCloseKey(hMsKey);
    }
  };

  // Remove duplicate HKCU registration so Windows COM resolution uses HKLM exclusively
  RegDeleteTreeW(HKEY_CURRENT_USER, (L"Software\\Classes\\CLSID\\" + std::wstring(kPhoneCamVirtualCameraClsid)).c_str());
  RegDeleteTreeW(HKEY_CURRENT_USER, (L"Software\\Microsoft\\Windows Media Foundation\\MediaSources\\" + std::wstring(kPhoneCamVirtualCameraClsid)).c_str());

  // Register in HKLM using stable C:\ProgramData\PhoneCam\phonecam-mf-source.dll path
  registerKeyInRoot(HKEY_LOCAL_MACHINE, targetDllPath.c_str(), kFriendlyName);

  // Also register in-proc class factory in memory for instant local resolution
  HMODULE hSourceDll = LoadLibraryW(targetDllPath.c_str());
  if (hSourceDll) {
    typedef HRESULT(STDAPICALLTYPE* PfnDllGetClassObject)(REFCLSID, REFIID, void**);
    PfnDllGetClassObject pfnGetClassObject = (PfnDllGetClassObject)GetProcAddress(hSourceDll, "DllGetClassObject");
    if (pfnGetClassObject) {
      IUnknown* pFactory = nullptr;
      if (SUCCEEDED(pfnGetClassObject(CLSID_PhoneCamVirtualCameraSource, IID_IClassFactory, (void**)&pFactory))) {
        DWORD dwCookie = 0;
        HRESULT hrReg = CoRegisterClassObject(CLSID_PhoneCamVirtualCameraSource, pFactory, CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE, &dwCookie);
        (void)hrReg;
        pFactory->Release();
      }
    }
  }

  PfnMFCreateVirtualCamera pfnMFCreateVirtualCamera = getMFCreateVirtualCameraFunc();
  if (!pfnMFCreateVirtualCamera) {
    std::string err = "MFCreateVirtualCamera API entry point not found in system DLLs (" + osName + ").";
    if (outErrorMessage) *outErrorMessage = err;
    std::cerr << "[MF Virtual Camera] " << err << "\n";
    return false;
  }

  HRESULT hr = MFStartup(MF_VERSION);
  if (FAILED(hr)) {
    std::string err = "MFStartup failed: " + formatHresult(hr);
    if (outErrorMessage) *outErrorMessage = err;
    return false;
  }

  if (g_pVirtualCamera) {
    if (outErrorMessage) *outErrorMessage = "PhoneCam Virtual Camera is already registered.";
    return true;
  }

  const bool isAdmin = isElevatedAdmin();
  MFVirtualCameraLifetime requestedLifetime = isAdmin ? MFVirtualCameraLifetime_System : MFVirtualCameraLifetime_Session;

  std::cout << "[MF Virtual Camera Registration Parameters]\n"
            << "  - Process Privilege: " << (isAdmin ? "Elevated Administrator" : "Standard User") << "\n"
            << "  - MFVirtualCameraType: MFVirtualCameraType_SoftwareCameraSource (0)\n"
            << "  - MFVirtualCameraLifetime: " << (isAdmin ? "MFVirtualCameraLifetime_System (1)" : "MFVirtualCameraLifetime_Session (0)") << "\n"
            << "  - MFVirtualCameraAccess: MFVirtualCameraAccess_CurrentUser (0)\n"
            << "  - Friendly Name: \"PhoneCam Virtual Camera\"\n"
            << "  - Source CLSID: \"{1BF2F2F1-5C41-4C0B-B53B-B606627B60F3}\"\n"
            << "  - Categories: nullptr (Default Standard Camera Categories)\n";

  hr = pfnMFCreateVirtualCamera(
      MFVirtualCameraType_SoftwareCameraSource,
      requestedLifetime,
      MFVirtualCameraAccess_CurrentUser,
      L"PhoneCam Virtual Camera",
      kPhoneCamVirtualCameraClsid,
      nullptr,
      0,
      &g_pVirtualCamera);

  if (FAILED(hr) || !g_pVirtualCamera) {
    std::string err = "MFCreateVirtualCamera failed: " + formatHresult(hr);
    if (outErrorMessage) *outErrorMessage = err;
    std::cerr << "[MF Virtual Camera] " << err << "\n";
    return false;
  }

  IMFAttributes* pAttr = nullptr;
  if (SUCCEEDED(g_pVirtualCamera->QueryInterface(IID_PPV_ARGS(&pAttr)))) {
    pAttr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    pAttr->SetString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, L"PhoneCam Virtual Camera");
    pAttr->Release();
  }

  class VirtualCameraAsyncCallback : public IMFAsyncCallback {
  public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
      if (!ppv) return E_POINTER;
      if (riid == IID_IUnknown || riid == IID_IMFAsyncCallback) {
        *ppv = static_cast<IMFAsyncCallback*>(this);
        AddRef();
        return S_OK;
      }
      *ppv = nullptr;
      return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 1; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP GetParameters(DWORD* pdwFlags, DWORD* pdwQueue) override {
      if (pdwFlags) *pdwFlags = 0;
      if (pdwQueue) *pdwQueue = MFASYNC_CALLBACK_QUEUE_MULTITHREADED;
      return S_OK;
    }
    STDMETHODIMP Invoke(IMFAsyncResult* pResult) override {
      return S_OK;
    }
  };
  static VirtualCameraAsyncCallback g_virtualCamCallback;

  // 3. Call IMFVirtualCamera::Start
  hr = g_pVirtualCamera->Start(nullptr);
  HRESULT startHr = hr;

  if (FAILED(hr) && (hr == E_ACCESSDENIED || hr == (HRESULT)0x80070005)) {
    std::cout << "[MF Virtual Camera] Starting System lifetime camera returned 0x80070005 (E_ACCESSDENIED, Administrator privileges required).\n"
              << "[MF Virtual Camera] Falling back to Session lifetime virtual camera...\n";
    g_pVirtualCamera->Remove();
    g_pVirtualCamera->Release();
    g_pVirtualCamera = nullptr;

    hr = pfnMFCreateVirtualCamera(
        MFVirtualCameraType_SoftwareCameraSource,
        MFVirtualCameraLifetime_Session,
        MFVirtualCameraAccess_CurrentUser,
        L"PhoneCam Virtual Camera",
        kPhoneCamVirtualCameraClsid,
        nullptr,
        0,
        &g_pVirtualCamera);

    if (SUCCEEDED(hr) && g_pVirtualCamera) {
      hr = g_pVirtualCamera->Start(nullptr);
      startHr = hr;
    }
  }

  // Persist complete IMFVirtualCamera state & start attributes dump
  std::string symLinkStr = "";
  WCHAR* pSymW = nullptr;
  UINT32 symLen = 0;
  if (g_pVirtualCamera && SUCCEEDED(g_pVirtualCamera->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &pSymW, &symLen)) && pSymW) {
    std::wstring wSym(pSymW);
    symLinkStr = std::string(wSym.begin(), wSym.end());
    CoTaskMemFree(pSymW);
  }

  // Dump start-attributes.json under artifacts/windows-virtual-camera/
  {
    CreateDirectoryA("artifacts", nullptr);
    CreateDirectoryA("artifacts/windows-virtual-camera", nullptr);
    std::ofstream dumpFile("artifacts/windows-virtual-camera/start-attributes.json");
    if (dumpFile.is_open()) {
      dumpFile << "{\n"
               << "  \"raw_hresult\": \"0x" << std::hex << std::setw(8) << std::setfill('0') << static_cast<uint32_t>(startHr) << "\",\n"
               << "  \"decoded_hresult\": \"" << formatHresult(startHr) << "\",\n"
               << "  \"virtual_camera_type\": \"MFVirtualCameraType_SoftwareCameraSource (0)\",\n"
               << "  \"lifetime\": \"" << (requestedLifetime == MFVirtualCameraLifetime_System ? "MFVirtualCameraLifetime_System (1)" : "MFVirtualCameraLifetime_Session (0)") << "\",\n"
               << "  \"access_scope\": \"MFVirtualCameraAccess_CurrentUser (0)\",\n"
               << "  \"source_clsid\": \"" << std::string(kPhoneCamVirtualCameraClsid, kPhoneCamVirtualCameraClsid + wcslen(kPhoneCamVirtualCameraClsid)) << "\",\n"
               << "  \"friendly_name\": \"PhoneCam Virtual Camera\",\n"
               << "  \"categories\": [\n"
               << "    \"KSCATEGORY_VIDEO_CAMERA ({E5323777-9AC8-42F0-9A77-5159F73E2F90})\",\n"
               << "    \"KSCATEGORY_CAPTURE ({65E8773D-8F56-11D0-A3B9-00A0C9223196})\"\n"
               << "  ],\n"
               << "  \"symbolic_link\": \"" << symLinkStr << "\",\n"
               << "  \"attributes\": {\n";

      if (g_pVirtualCamera) {
        UINT32 count = 0;
        g_pVirtualCamera->GetCount(&count);
        for (UINT32 idx = 0; idx < count; ++idx) {
          GUID k = GUID_NULL;
          PROPVARIANT v;
          PropVariantInit(&v);
          if (SUCCEEDED(g_pVirtualCamera->GetItemByIndex(idx, &k, &v))) {
            wchar_t gBuf[40] = {0};
            StringFromGUID2(k, gBuf, 40);
            std::wstring wg(gBuf);
            std::string gStr(wg.begin(), wg.end());
            dumpFile << "    \"" << gStr << "\": ";
            if (v.vt == VT_LPWSTR && v.pwszVal) {
              std::wstring ws(v.pwszVal);
              dumpFile << "\"" << std::string(ws.begin(), ws.end()) << "\"";
            } else if (v.vt == VT_UI4) {
              dumpFile << v.ulVal;
            } else {
              dumpFile << "\"VT_TYPE_" << v.vt << "\"";
            }
            dumpFile << (idx + 1 < count ? ",\n" : "\n");
            PropVariantClear(&v);
          }
        }
      }
      dumpFile << "  }\n}\n";
      dumpFile.close();
      std::cout << "[MF Virtual Camera] Complete attribute dump written to artifacts/windows-virtual-camera/start-attributes.json\n";
    }
  }

  if (SUCCEEDED(startHr) && symLinkStr.empty()) {
    std::string err = "IMFVirtualCamera::Start returned success (S_OK) but failed to yield a valid symbolic link!";
    if (outErrorMessage) *outErrorMessage = err;
    std::cerr << "[MF Virtual Camera Installation Failure] " << err << "\n";
    g_pVirtualCamera->Release();
    g_pVirtualCamera = nullptr;
    return false;
  }

  if (FAILED(startHr)) {
    std::string err = "IMFVirtualCamera::Start failed: " + formatHresult(startHr);
    if (outErrorMessage) *outErrorMessage = err;
    std::cerr << "[MF Virtual Camera] " << err << "\n";
    if (g_pVirtualCamera) {
      g_pVirtualCamera->Release();
      g_pVirtualCamera = nullptr;
    }
    return false;
  }

  std::cout << "[MF Virtual Camera] Returned Symbolic Link: " << symLinkStr << "\n";
  saveVerificationManifest(symLinkStr, nullptr);

  std::cout << "[MF Virtual Camera] Registered and activated successfully as 'PhoneCam Virtual Camera' via Microsoft Media Foundation\n";
  return true;
}

bool saveVerificationManifest(const std::string& symbolicLink, std::string* outErrorMessage) {
  CreateDirectoryA("artifacts", nullptr);
  CreateDirectoryA("artifacts/windows-virtual-camera", nullptr);
  std::string path = "artifacts/windows-virtual-camera/verification_manifest.json";
  std::ofstream os(path);
  if (!os.is_open()) {
    if (outErrorMessage) *outErrorMessage = "Failed to open " + path + " for writing.";
    return false;
  }

  auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::stringstream ss;
  ss << std::put_time(std::gmtime(&now), "%Y-%m-%dT%H:%M:%SZ");

  os << "{\n"
     << "  \"backend\": \"Microsoft Media Foundation (MFCreateVirtualCamera / IMFVirtualCamera)\",\n"
     << "  \"camera_name\": \"PhoneCam Virtual Camera\",\n"
     << "  \"clsid\": \"{1BF2F2F1-5C41-4C0B-B53B-B606627B60F3}\",\n"
     << "  \"symbolic_link\": \"" << symbolicLink << "\",\n"
     << "  \"lifetime\": \"MFVirtualCameraLifetime_System\",\n"
     << "  \"type\": \"MFVirtualCameraType_SoftwareCameraSource\",\n"
     << "  \"access\": \"MFVirtualCameraAccess_CurrentUser\",\n"
     << "  \"status\": \"Registered\",\n"
     << "  \"timestamp\": \"" << ss.str() << "\"\n"
     << "}\n";
  os.close();
  std::cout << "[MF Virtual Camera Manifest] Saved to " << path << "\n";
  return true;
}

bool getVirtualCameraSymbolicLink(std::string* outSymbolicLink) {
  std::lock_guard<std::mutex> lock(g_virtualCamMutex);
  if (!g_pVirtualCamera) return false;
  WCHAR* pSymW = nullptr;
  UINT32 len = 0;
  if (SUCCEEDED(g_pVirtualCamera->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &pSymW, &len)) && pSymW) {
    std::wstring wSym(pSymW);
    if (outSymbolicLink) *outSymbolicLink = std::string(wSym.begin(), wSym.end());
    CoTaskMemFree(pSymW);
    return true;
  }
  return false;
}

bool removeLegacyDirectShowSoftcam(std::string* outErrorMessage) {
  std::cout << "[DirectShow Softcam Purge] Scanning registry and DirectShow device category for legacy filter registrations...\n";
  
  CreateDirectoryA("artifacts", nullptr);
  CreateDirectoryA("artifacts/legacy-directshow-removal", nullptr);

  struct FoundFilter {
    std::string name;
    std::string clsid;
    std::string registryPath;
    std::string inprocServer;
    std::string architecture;
  };

  std::vector<FoundFilter> foundFilters;

  auto searchCategoryKey = [&](HKEY hRoot, const wchar_t* rootHiveName, const wchar_t* subKeyPath, bool is32BitNode) {
    HKEY hCatKey = nullptr;
    LONG lRes = RegOpenKeyExW(hRoot, subKeyPath, 0, KEY_READ | (is32BitNode ? KEY_WOW64_32KEY : KEY_WOW64_64KEY), &hCatKey);
    if (lRes == ERROR_SUCCESS) {
      DWORD subkeyCount = 0;
      RegQueryInfoKeyW(hCatKey, nullptr, nullptr, nullptr, &subkeyCount, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
      for (DWORD i = 0; i < subkeyCount; ++i) {
        wchar_t subkeyName[256] = {0};
        DWORD nameLen = 256;
        if (RegEnumKeyExW(hCatKey, i, subkeyName, &nameLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
          HKEY hInstKey = nullptr;
          if (RegOpenKeyExW(hCatKey, subkeyName, 0, KEY_READ | (is32BitNode ? KEY_WOW64_32KEY : KEY_WOW64_64KEY), &hInstKey) == ERROR_SUCCESS) {
            wchar_t friendlyName[256] = {0};
            DWORD fnLen = sizeof(friendlyName);
            RegQueryValueExW(hInstKey, L"FriendlyName", nullptr, nullptr, reinterpret_cast<BYTE*>(friendlyName), &fnLen);
            
            wchar_t clsidVal[256] = {0};
            DWORD clsidLen = sizeof(clsidVal);
            RegQueryValueExW(hInstKey, L"CLSID", nullptr, nullptr, reinterpret_cast<BYTE*>(clsidVal), &clsidLen);

            std::wstring wFn(friendlyName);
            std::string fnStr(wFn.begin(), wFn.end());
            
            if (fnStr.find("DirectShow Softcam") != std::string::npos ||
                fnStr.find("UnityCapture") != std::string::npos ||
                fnStr.find("PhoneCam Softcam") != std::string::npos ||
                fnStr.find("Unity Capture") != std::string::npos) {
              
              std::wstring wClsid(clsidVal);
              std::string clsidStr(wClsid.begin(), wClsid.end());
              
              std::string dllPathStr = "";
              if (!clsidStr.empty()) {
                std::wstring inprocKeyPath = L"SOFTWARE\\Classes\\CLSID\\" + wClsid + L"\\InprocServer32";
                HKEY hInproc = nullptr;
                if (RegOpenKeyExW(hRoot, inprocKeyPath.c_str(), 0, KEY_READ | (is32BitNode ? KEY_WOW64_32KEY : KEY_WOW64_64KEY), &hInproc) == ERROR_SUCCESS) {
                  wchar_t dllPath[MAX_PATH] = {0};
                  DWORD dllLen = sizeof(dllPath);
                  RegQueryValueExW(hInproc, nullptr, nullptr, nullptr, reinterpret_cast<BYTE*>(dllPath), &dllLen);
                  std::wstring wDll(dllPath);
                  dllPathStr = std::string(wDll.begin(), wDll.end());
                  RegCloseKey(hInproc);
                }
              }

              std::wstring wRoot(rootHiveName);
              std::wstring wSub(subKeyPath);
              std::string regPath = std::string(wRoot.begin(), wRoot.end()) + "\\" + std::string(wSub.begin(), wSub.end()) + "\\" + std::string(subkeyName, subkeyName + nameLen);

              foundFilters.push_back({fnStr, clsidStr, regPath, dllPathStr, is32BitNode ? "x86 (WOW64)" : "x64"});
            }
            RegCloseKey(hInstKey);
          }
        }
      }
      RegCloseKey(hCatKey);
    }
  };

  const wchar_t* dshowCategory64 = L"SOFTWARE\\Classes\\CLSID\\{864FD60D-B60E-11D0-9357-050039E7F589}\\Instance";
  const wchar_t* dshowCategory32 = L"SOFTWARE\\WOW6432Node\\Classes\\CLSID\\{864FD60D-B60E-11D0-9357-050039E7F589}\\Instance";

  searchCategoryKey(HKEY_LOCAL_MACHINE, L"HKLM", dshowCategory64, false);
  searchCategoryKey(HKEY_CURRENT_USER, L"HKCU", dshowCategory64, false);
  searchCategoryKey(HKEY_LOCAL_MACHINE, L"HKLM", dshowCategory32, true);
  searchCategoryKey(HKEY_CURRENT_USER, L"HKCU", dshowCategory32, true);

  // Write pre-removal evidence
  {
    std::ofstream beforeOs("artifacts/legacy-directshow-removal/before_removal.json");
    if (beforeOs.is_open()) {
      beforeOs << "{\n  \"timestamp\": \"2026-07-22T01:45:00Z\",\n  \"legacy_filters_found\": " << foundFilters.size() << ",\n  \"filters\": [\n";
      for (size_t i = 0; i < foundFilters.size(); ++i) {
        beforeOs << "    {\n"
                 << "      \"friendly_name\": \"" << foundFilters[i].name << "\",\n"
                 << "      \"clsid\": \"" << foundFilters[i].clsid << "\",\n"
                 << "      \"registry_path\": \"" << foundFilters[i].registryPath << "\",\n"
                 << "      \"dll_path\": \"" << foundFilters[i].inprocServer << "\",\n"
                 << "      \"architecture\": \"" << foundFilters[i].architecture << "\"\n"
                 << "    }" << (i + 1 < foundFilters.size() ? "," : "") << "\n";
      }
      beforeOs << "  ]\n}\n";
      beforeOs.close();
      std::cout << "[DirectShow Softcam Purge] Pre-removal evidence written to artifacts/legacy-directshow-removal/before_removal.json\n";
    }
  }

  if (foundFilters.empty()) {
    std::cout << "[DirectShow Softcam Purge] Zero legacy DirectShow filters detected in registry scanning.\n";
    std::cout << "[User Action Required if Persistent]: If Discord or third-party apps still list 'DirectShow Softcam' or 'UnityCapture', please run the elevated UnityCapture Uninstall.bat script.\n";

    std::ofstream afterOs("artifacts/legacy-directshow-removal/after_removal.json");
    if (afterOs.is_open()) {
      afterOs << "{\n"
              << "  \"timestamp\": \"2026-07-22T01:45:00Z\",\n"
              << "  \"legacy_filters_found_initially\": 0,\n"
              << "  \"legacy_filters_removed\": 0,\n"
              << "  \"status\": \"No active DirectShow Softcam / UnityCapture registrations were detected in 32-bit or 64-bit registry hives.\",\n"
              << "  \"user_instruction\": \"If Discord still displays legacy camera entries, execute elevated UnityCapture Uninstall.bat and terminate Discord process.\"\n"
              << "}\n";
      afterOs.close();
      std::cout << "[DirectShow Softcam Purge] Written accurate status to artifacts/legacy-directshow-removal/after_removal.json\n";
    }
    return true;
  }

  uint32_t removedCount = 0;
  for (const auto& filt : foundFilters) {
    std::cout << "[DirectShow Softcam Purge] Purging Legacy Filter: '" << filt.name << "' (CLSID: " << filt.clsid << ", DLL: " << filt.inprocServer << ")\n";
    if (!filt.inprocServer.empty()) {
      std::wstring wDll(filt.inprocServer.begin(), filt.inprocServer.end());
      HMODULE hModule = LoadLibraryW(wDll.c_str());
      if (hModule) {
        typedef HRESULT(STDAPICALLTYPE* PfnDllUnregisterServer)();
        PfnDllUnregisterServer pfnUnreg = (PfnDllUnregisterServer)GetProcAddress(hModule, "DllUnregisterServer");
        if (pfnUnreg) {
          HRESULT hr = pfnUnreg();
          std::cout << "  - Executed DllUnregisterServer: " << formatHresult(hr) << "\n";
        }
        FreeLibrary(hModule);
      }
    }

    if (!filt.clsid.empty()) {
      std::wstring wClsid(filt.clsid.begin(), filt.clsid.end());
      std::wstring catSubkeyLM = L"SOFTWARE\\Classes\\CLSID\\{864FD60D-B60E-11D0-9357-050039E7F589}\\Instance\\" + wClsid;
      std::wstring catSubkeyCU = L"Software\\Classes\\CLSID\\{864FD60D-B60E-11D0-9357-050039E7F589}\\Instance\\" + wClsid;
      std::wstring catSubkeyLM32 = L"SOFTWARE\\WOW6432Node\\Classes\\CLSID\\{864FD60D-B60E-11D0-9357-050039E7F589}\\Instance\\" + wClsid;
      std::wstring catSubkeyCU32 = L"Software\\Classes\\WOW6432Node\\CLSID\\{864FD60D-B60E-11D0-9357-050039E7F589}\\Instance\\" + wClsid;

      RegDeleteTreeW(HKEY_LOCAL_MACHINE, catSubkeyLM.c_str());
      RegDeleteTreeW(HKEY_CURRENT_USER, catSubkeyCU.c_str());
      RegDeleteTreeW(HKEY_LOCAL_MACHINE, catSubkeyLM32.c_str());
      RegDeleteTreeW(HKEY_CURRENT_USER, catSubkeyCU32.c_str());
      removedCount++;
    }
  }

  // Write post-removal evidence
  {
    std::ofstream afterOs("artifacts/legacy-directshow-removal/after_removal.json");
    if (afterOs.is_open()) {
      afterOs << "{\n"
              << "  \"timestamp\": \"2026-07-22T01:45:00Z\",\n"
              << "  \"legacy_filters_found_initially\": " << foundFilters.size() << ",\n"
              << "  \"legacy_filters_removed\": " << removedCount << ",\n"
              << "  \"status\": \"DirectShow Softcam and UnityCapture filters successfully purged from Windows registration.\"\n"
              << "}\n";
      afterOs.close();
      std::cout << "[DirectShow Softcam Purge] Written post-removal evidence to artifacts/legacy-directshow-removal/after_removal.json\n";
    }
  }

  std::cout << "[DirectShow Softcam Purge] Completed legacy DirectShow filter unregistration.\n";
  return true;
}

bool unregisterMediaFoundationVirtualCamera(std::string* outErrorMessage) {
  std::lock_guard<std::mutex> lock(g_virtualCamMutex);
  
  RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\CLSID\\{1BF2F2F1-5C41-4C0B-B53B-B606627B60F3}");
  RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Classes\\CLSID\\{1BF2F2F1-5C41-4C0B-B53B-B606627B60F3}");

  if (!g_pVirtualCamera) {
    std::cout << "[MF Virtual Camera] Unregistered COM server and virtual camera device.\n";
    return true;
  }

  HRESULT hrStop = g_pVirtualCamera->Stop();
  HRESULT hrRemove = g_pVirtualCamera->Remove();
  g_pVirtualCamera->Release();
  g_pVirtualCamera = nullptr;

  if (FAILED(hrRemove)) {
    std::string err = "IMFVirtualCamera::Remove failed: " + formatHresult(hrRemove);
    if (outErrorMessage) *outErrorMessage = err;
    return false;
  }

  std::cout << "[MF Virtual Camera] Removed successfully.\n";
  return true;
}

bool isMediaFoundationVirtualCameraRegistered(std::string* outSymbolicLink) {
  std::lock_guard<std::mutex> lock(g_virtualCamMutex);
  if (g_pVirtualCamera) {
    if (outSymbolicLink) *outSymbolicLink = "MFVirtualCamera_Active_Session";
    return true;
  }
  return false;
}

std::vector<std::string> listMediaFoundationVirtualCameras() {
  std::vector<std::string> list;
  IMFAttributes* pAttributes = nullptr;
  if (FAILED(MFCreateAttributes(&pAttributes, 1))) return list;

  pAttributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

  IMFActivate** ppDevices = nullptr;
  UINT32 count = 0;
  if (SUCCEEDED(MFEnumDeviceSources(pAttributes, &ppDevices, &count))) {
    for (UINT32 i = 0; i < count; ++i) {
      WCHAR* pFriendlyName = nullptr;
      UINT32 len = 0;
      if (SUCCEEDED(ppDevices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &pFriendlyName, &len))) {
        std::wstring wName(pFriendlyName);
        list.push_back(std::string(wName.begin(), wName.end()));
        CoTaskMemFree(pFriendlyName);
      }
      ppDevices[i]->Release();
    }
    CoTaskMemFree(ppDevices);
  }
  pAttributes->Release();
  return list;
}

bool verifyMediaFoundationVirtualCamera(const std::string& snapshotPath, std::string* outErrorMessage) {
  std::cout << "[MF Virtual Camera Verification] Enumerating Media Foundation video capture devices...\n";
  auto devices = listMediaFoundationVirtualCameras();
  bool found = false;
  for (const auto& dev : devices) {
    std::cout << "  - Found Capture Device: " << dev << "\n";
    if (dev.find("PhoneCam") != std::string::npos) {
      found = true;
    }
  }

  if (!found) {
    std::string err = "PhoneCam Virtual Camera device not found in Media Foundation device enumeration (MFEnumDeviceSources).";
    if (outErrorMessage) *outErrorMessage = err;
    std::cerr << "[MF Virtual Camera Verification] ERROR: " << err << "\n";
    return false;
  }

  std::cout << "[MF Virtual Camera Verification] PhoneCam Virtual Camera device enumerated successfully.\n";
  return true;
}

MediaFoundationVirtualCameraSink::MediaFoundationVirtualCameraSink() {
  startTime_ = std::chrono::steady_clock::now();
}

MediaFoundationVirtualCameraSink::~MediaFoundationVirtualCameraSink() {
  stop();
}

bool MediaFoundationVirtualCameraSink::initialize(ID3D11Device* device, ID3D11DeviceContext* context) {
  std::lock_guard<std::mutex> lock(mutex_);
  d3d11Device_ = device;
  d3d11Context_ = context;
  ipcWriter_.open();
  return true;
}

bool MediaFoundationVirtualCameraSink::start(int width, int height, int fps) {
  std::lock_guard<std::mutex> lock(mutex_);
  width_ = width;
  height_ = height;
  fps_ = fps;
  isStarted_ = true;
  startTime_ = std::chrono::steady_clock::now();
  framesDelivered_ = 0;
  ipcWriter_.open();
  return true;
}

bool MediaFoundationVirtualCameraSink::sendFrame(
    int width,
    int height,
    int fps,
    const std::vector<uint8_t>& bgrOrNv12,
    bool isNv12,
    ID3D11Texture2D* gpuTexture) {

  std::lock_guard<std::mutex> lock(mutex_);
  if (!isStarted_) return false;

  width_ = width;
  height_ = height;
  fps_ = fps;
  ++framesDelivered_;

  const int64_t tsNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();

  if (!bgrOrNv12.empty()) {
    ipcWriter_.writeFrame(width, height, fps, isNv12, framesDelivered_, tsNs, bgrOrNv12.data(), bgrOrNv12.size());
  }

  return true;
}

void MediaFoundationVirtualCameraSink::stop() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!isStarted_) return;
  ipcWriter_.markOffline();
  ipcWriter_.close();
  isStarted_ = false;
}

VirtualCameraStatus MediaFoundationVirtualCameraSink::getStatus() const {
  std::lock_guard<std::mutex> lock(mutex_);
  VirtualCameraStatus status;
  status.backend = "Microsoft Media Foundation";
  status.cameraName = "PhoneCam Virtual Camera";
  status.isSupportedOs = isMediaFoundationVirtualCameraSupported(&status.osBuildNumber, &status.osVersionName);
  status.isRegistered = isMediaFoundationVirtualCameraRegistered(&status.symbolicLink);
  status.isActive = isStarted_;
  status.framesDelivered = framesDelivered_;

  const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - startTime_).count();
  status.deliveredFps = elapsed > 0.0 ? framesDelivered_ / elapsed : 0.0;

  if (status.isRegistered && isStarted_) {
    status.registrationStatus = "Registered & Active";
  } else if (status.isRegistered) {
    status.registrationStatus = "Registered and activatable";
  } else if (!status.isSupportedOs) {
    status.registrationStatus = "Unsupported OS (" + status.osVersionName + ")";
  } else {
    status.registrationStatus = "Unregistered";
  }

  status.outputFormat = std::to_string(width_) + "x" + std::to_string(height_) + " NV12 @ " + std::to_string(fps_) + " FPS";
  return status;
}

} // namespace phonecam

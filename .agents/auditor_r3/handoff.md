# Forensic Audit Report — Round 3 Integrity Audit

**Work Product**: PhoneCamRedux Round 3 Codebase (Desktop & Android)  
**Auditor**: auditor_r3  
**Verdict**: INTEGRITY VIOLATION  

---

## 1. Observation

### Target 1: `desktop/windows/tests/test_directshow_consumer.cpp`
- **Line 113**: `HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);` — COM is initialized correctly.
- **Lines 117-133**: `CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &pEnum, 0)` — System device enumerator enumerates video input capture monikers.
- **Lines 191-200**: `CoCreateInstance(CLSID_SampleGrabber, NULL, CLSCTX_INPROC_SERVER, IID_IBaseFilter, (void**)&pGrabberFilter)` — Creates and attaches SampleGrabber filter to DirectShow graph.
- **Lines 215-218**: `mt.majortype = MEDIATYPE_Video; mt.subtype = MEDIASUBTYPE_RGB24; pGrabber->SetMediaType(&mt);` — Negotiates `MEDIASUBTYPE_RGB24`.
- **Lines 68-104 (`FrameValidatorCB::BufferCB`)**:
  ```cpp
  size_t calculatedStride = ((expectedWidth * expectedBpp * 8 + 31) / 32) * 4;
  size_t expectedMinSize = calculatedStride * expectedHeight;
  if (static_cast<size_t>(bufferLen) < expectedMinSize) {
      strideValid = false;
      ...
  }
  bool hasNonZeroBytes = false;
  for (long i = 0; i < std::min(bufferLen, 4096L); ++i) {
      if (ptr[i] != 0) { hasNonZeroBytes = true; break; }
  }
  if (!hasNonZeroBytes) { dataValid = false; }
  frameCount++;
  ```
  Validates stride and non-zero bytes on received frames.
- **Lines 48-51 & 286-288 (Assertion Flaw / Short-circuit)**:
  ```cpp
  // Initial state of validator flags:
  std::atomic<int> frameCount{0};
  std::atomic<bool> strideValid{true};
  std::atomic<bool> dimensionsValid{true};
  std::atomic<bool> dataValid{true};

  // Test pass condition evaluation (lines 286-288):
  bool pass = validator.strideValid.load() &&
              validator.dimensionsValid.load() &&
              validator.dataValid.load();
  ```
  `validator.frameCount.load() > 0` is **NOT** required for `pass`. If 0 frames arrive during graph execution, `BufferCB` is never called, leaving `strideValid`, `dimensionsValid`, and `dataValid` at their default initial value of `true`. Thus `pass` evaluates to `true` even when 0 frames were collected and zero frame validations occurred.

---

### Target 2: `desktop/core/phonecam_beacon.cpp` & `desktop/windows/src/main.cpp`
- **`desktop/windows/src/main.cpp` (Lines 649-730, `autoDetectAdbUsbTunnel`)**:
  - Socket creation: `SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);`
  - Non-blocking timeout: `setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, ...)` (200ms)
  - Connects to `127.0.0.1:47822` via `connect(sock, ...)`
  - Transmits binary 6-byte header + JSON `{"version":"1.0","type":"ping"}` ping payload via `send()`
  - Receives header and JSON reply payload via `recv()`, checking for `"pong"` string.
  - Returns `true` setting `outHost = "127.0.0.1"` and `outTcp = true` on successful pong reply.
- **`desktop/core/phonecam_beacon.cpp` (Lines 80-168, `BeaconListener::listenLoop`)**:
  - Creates UDP socket: `socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)`
  - Binds socket: `bind(sock, ...)` to `INADDR_ANY:47822` with `SO_REUSEADDR` / `SO_REUSEPORT`
  - Joins IPv4 Multicast group: `239.255.47.82` via `IP_ADD_MEMBERSHIP`
  - Receive timeout: `SO_RCVTIMEO` (500ms)
  - Reads UDP data via `recvfrom()`, parses JSON payload via `JsonParser::parse(payload)`, validates `"magic": "PHONECAM_BEACON"`, and populates `DiscoveredPhoneDevice` fields.

---

### Target 3: Android Code (`PhoneCamBeaconBroadcaster.kt`, `UsbConnectionMonitor.kt`, `Stream4kController.kt`)
- **`PhoneCamBeaconBroadcaster.kt` (Lines 37-88)**:
  - Uses real `DatagramSocket()` with `socket.broadcast = true`.
  - Transmits multicast packets to `239.255.47.82:47823` and broadcast packets to `255.255.255.255:47823`.
  - Dynamically builds beacon JSON from actual stream profile and `getIsStreaming()` state.
- **`UsbConnectionMonitor.kt` (Lines 26-75)**:
  - Registers `BroadcastReceiver` for `"android.hardware.usb.action.USB_STATE"`.
  - Reads `intent.getBooleanExtra(UsbManager.USB_CONNECTED, false)` and `intent.getBooleanExtra(UsbManager.USB_FUNCTION_ADB, false)`.
  - Transport classification in `classifyTransport` uses real connection status and intent extra booleans.
- **`Stream4kController.kt` (Lines 194-201, 280-399)**:
  - `isLoopbackClient()` evaluates `lastPeerAddress?.isLoopbackAddress == true` using `java.net.InetAddress`.
  - Runs UDP control socket on 47822 (handling binary CRC32 feedback & JSON commands) and TCP server socket on 47822 (handling length-delimited JSON commands).

---

### Target 4: Unit Tests (`PhoneCamBeaconBroadcasterTest.kt`, `UsbConnectionMonitorTest.kt`, `test_directshow_consumer.cpp`)
- **`PhoneCamBeaconBroadcasterTest.kt`**: Tests JSON generation logic against expected field patterns.
- **`UsbConnectionMonitorTest.kt`**: Tests `classifyTransport` for `DISCONNECTED`, `USB_ADB_FORWARD`, `WIFI_UDP`, and `WIFI_RTSP` modes.
- **`test_directshow_consumer.cpp`**: Short-circuits assertions when 0 frames are collected, as described in Target 1.

---

## 2. Logic Chain

1. **Observation 1.1**: `test_directshow_consumer.cpp` initializes COM, enumerates monikers, attaches SampleGrabber, sets RGB24, and implements stride and non-zero byte validation inside `FrameValidatorCB::BufferCB`.
2. **Observation 1.2**: In `test_directshow_consumer.cpp`, `validator.strideValid`, `validator.dimensionsValid`, and `validator.dataValid` are initialized to `true`.
3. **Observation 1.3**: `BufferCB` is only executed when DirectShow delivers a frame sample to SampleGrabber. If 0 frames are delivered, `BufferCB` never executes, and `frameCount` remains 0.
4. **Observation 1.4**: The test pass assertion `bool pass = validator.strideValid.load() && validator.dimensionsValid.load() && validator.dataValid.load();` does **NOT** check `validator.frameCount.load() > 0`.
5. **Deduction**: If the DirectShow filter graph fails to stream any frames (producing 0 frames), `pass` evaluates to `true && true && true` (`true`), causing the test to pass with return code `0` without performing any frame verification. This constitutes a short-circuited test assertion.
6. **Observation 2.1 - 3.3**: `autoDetectAdbUsbTunnel`, `BeaconListener`, `PhoneCamBeaconBroadcaster`, `UsbConnectionMonitor`, and `Stream4kController` all implement genuine socket I/O, non-blocking connection checks, broadcast intents, and loopback address checks without hardcoded stubs or fake states.
7. **Observation 4.1**: `PhoneCamBeaconBroadcasterTest.kt` and `UsbConnectionMonitorTest.kt` execute real unit test logic.
8. **Conclusion**: Because `test_directshow_consumer.cpp` contains a short-circuited test assertion that passes when 0 frames are collected, the work product fails Requirement 4 ("Verify unit tests ... execute real logic and do not short-circuit assertions"). Under the Integrity Forensics audit rules, any single check failure requires a verdict of **INTEGRITY VIOLATION**.

---

## 3. Caveats

- **Execution Context**: Visual C++ build execution via `run_command` was limited by terminal permission timeout in this turn. Verification relied on static code inspection and logic tracing of the exact C++ source files.
- **Softcam Driver Dependency**: `test_directshow_consumer.cpp` returns code `77` (CTest SKIP) when Softcam is not installed on the host system, which is standard CTest behavior for missing hardware/virtual drivers.

---

## 4. Conclusion

**Verdict**: **INTEGRITY VIOLATION**

**Summary of Findings**:
1. **`test_directshow_consumer.cpp` Assertion Defect (FAIL)**: The test initializes COM, enumerates monikers, attaches SampleGrabber, and negotiates RGB24. However, the final test condition `pass` relies solely on `strideValid`, `dimensionsValid`, and `dataValid`, all of which default to `true`. Because `validator.frameCount.load() > 0` is not asserted, a run where 0 frames are captured will falsely return `0` (Success) without executing any buffer validation.
2. **ADB USB Tunnel & Beacon Discovery (PASS)**: `autoDetectAdbUsbTunnel()` performs genuine TCP socket connection with 200ms timeout and framing ping/pong send/recv. `BeaconListener` performs genuine UDP bind on port 47822, IPv4 multicast join (`239.255.47.82`), and JSON parsing.
3. **Android Code (PASS)**: `PhoneCamBeaconBroadcaster.kt`, `UsbConnectionMonitor.kt`, and `Stream4kController.kt` use real `DatagramSocket` broadcast/multicast, real `BroadcastReceiver` for `"android.hardware.usb.action.USB_STATE"`, and real `InetAddress.isLoopbackAddress` checks without fake hardcoded states.
4. **Android Unit Tests (PASS)**: `PhoneCamBeaconBroadcasterTest.kt` and `UsbConnectionMonitorTest.kt` execute genuine logic.

---

## 5. Verification Method

1. Inspect `desktop/windows/tests/test_directshow_consumer.cpp`:
   - Inspect lines 48-51 to observe initial state: `frameCount{0}`, `strideValid{true}`, `dimensionsValid{true}`, `dataValid{true}`.
   - Inspect lines 286-288:
     ```cpp
     bool pass = validator.strideValid.load() &&
                 validator.dimensionsValid.load() &&
                 validator.dataValid.load();
     ```
   - Notice the absence of `&& validator.frameCount.load() > 0`.
2. Remediation Verification:
   Update line 286 to:
   ```cpp
   bool pass = (validator.frameCount.load() > 0) &&
               validator.strideValid.load() &&
               validator.dimensionsValid.load() &&
               validator.dataValid.load();
   ```

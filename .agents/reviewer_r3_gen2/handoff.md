# Handoff Report — PhoneCamRedux Round 3 Re-Review

**Reviewer**: `reviewer_r3_gen2`  
**Date**: 2026-07-21  
**Verdict**: **REQUEST_CHANGES**

---

## Executive Summary

Re-evaluation of the 5 remediated findings for Round 3 was performed through static code inspection, dynamic testing, thread-safety analysis, and CTest execution.

- **4 out of 5 items** fully pass verification with high quality and no integrity violations.
- **1 Major Finding** was identified: `test_directshow_consumer.cpp` returns exit code `2` instead of `77` when DirectShow `CLSID_SampleGrabber` COM filter creation fails. Consequently, running `ctest` on Windows environments where `qedit.dll` / `SampleGrabber` is unregistered causes test failure (`***Failed`) instead of being handled by `SKIP_RETURN_CODE 77`.

---

## 1. Item-by-Item Observations

### Item 1: `Stream4kController.kt` — Dynamic Capability Ladder Serialization
- **File**: `android/app/src/main/java/com/phonecam/stream4k/Stream4kController.kt` (lines 427–433, 67–76)
- **Observation**:
  ```kotlin
  "ping" -> {
      val ladders = probeLadders()
      val ladderJson = ladders.joinToString(separator = ",", prefix = "[", postfix = "]") { l ->
          "{\"width\":${l.width},\"height\":${l.height},\"fps\":${l.fps},\"bitrate\":${l.bitrateBps}}"
      }
      "{\"version\":\"1.0\",\"type\":\"pong\",\"device_name\":\"Android Phone\",\"capabilities\":{\"ladder\":$ladderJson},\"state\":\"${if (isStreaming()) "streaming" else "idle"}\"}"
  }
  ```
- **Status**: **PASS**. Hardware probing via `probeLadders()` dynamically serializes support ladders into JSON. Verified by unit test `Stream4kControllerTest.kt::testPingSerializesHardwareCapabilitiesLadderDynamically`.

### Item 2: `desktop/windows/src/main.cpp` — Non-blocking ADB Tunnel Auto-Detection & Socket Cleanup
- **File**: `desktop/windows/src/main.cpp` (lines 649–794 in `autoDetectAdbUsbTunnel()`)
- **Observation**:
  - `ioctlsocket(sock, FIONBIO, &mode)` (mode=1) sets non-blocking mode.
  - `connect()` handles `WSAEWOULDBLOCK`.
  - `select(0, nullptr, &writefds, &exceptfds, &tv)` uses a 200 ms timeout (`tv_sec = 0`, `tv_usec = 200000`).
  - `getsockopt(sock, SOL_SOCKET, SO_ERROR, ...)` validates connection status.
  - `closesocket(sock)` and `WSACleanup()` are properly invoked on all exit paths (lines 657, 674, 694, 702, 788–790).
- **Status**: **PASS**. Conforms to non-blocking WinSock requirements and guarantees cleanup.

### Item 3: `desktop/windows/tests/test_directshow_consumer.cpp` — Assertions, Cleanup, Mutex & Zero-Frame Handling
- **File**: `desktop/windows/tests/test_directshow_consumer.cpp` (lines 54–65, 205–212, 285–288, 307–319)
- **Observation**:
  - `pass` condition asserts `validator.frameCount.load() > 0` (lines 307–310).
  - Memory cleanup uses `CoTaskMemFree(connMt.pbFormat)` (lines 285–288).
  - `std::mutex errMutex` synchronizes `errorMessage` across threads via `setErrorMessage()` / `getErrorMessage()` (lines 54–65).
  - Zero-frame handling assigns `"No frames were received during test execution."` and fails (lines 314–315).
  - **Issue Identified**: Line 211 returns `return 2;` when `CoCreateInstance(CLSID_SampleGrabber, ...)` fails (`!pGrabberFilter`).
- **Status**: **REQUEST_CHANGES** (due to return code 2 on missing SampleGrabber filter).

### Item 4: `desktop/core/phonecam_beacon.cpp` — Device Selection by Requested Name or IP
- **File**: `desktop/core/phonecam_beacon.cpp` (lines 189–205 in `selectDeviceFromList()`)
- **Observation**:
  ```cpp
  if (!requestedNameOrIp.empty()) {
      for (const auto& dev : devices) {
          if (dev.deviceName.find(requestedNameOrIp) != std::string::npos || dev.ip == requestedNameOrIp || dev.deviceId == requestedNameOrIp) {
              return dev;
          }
      }
      std::cerr << "Requested device '" << requestedNameOrIp << "' not found in beacon list. Falling back to pick-list.\n";
  }
  ```
- **Status**: **PASS**. Substring match on device name and exact matches on IP / device ID are checked, falling back gracefully if not found.

### Item 5: `desktop/windows/CMakeLists.txt` — CTest SKIP Property
- **File**: `desktop/windows/CMakeLists.txt` (line 79)
- **Observation**:
  ```cmake
  set_tests_properties(test_directshow_consumer PROPERTIES SKIP_RETURN_CODE 77)
  ```
- **Status**: **PASS**. CTest property `SKIP_RETURN_CODE 77` is correctly configured in CMake.

---

## 2. Logic Chain

1. In `test_directshow_consumer.cpp`, lines 146 and 180 return `77` when video capture devices or target monikers are missing, allowing CTest to treat the test as `***Skipped`.
2. However, line 211 returns `2` when `CoCreateInstance(CLSID_SampleGrabber, ...)` fails to instantiate the `SampleGrabber` filter.
3. On modern Windows 10/11 systems without `qedit.dll` registered in COM, `CoCreateInstance(CLSID_SampleGrabber)` returns `NULL`.
4. Because line 211 returns `2` (instead of `77`), CTest marks `test_directshow_consumer` as `***Failed` instead of `***Skipped`, causing `ctest` to exit with failure code 1.

---

## 3. Findings & Required Fix

### Major Finding 1: `test_directshow_consumer.cpp` returns exit code 2 instead of 77 on missing `SampleGrabber` COM filter

- **Where**: `desktop/windows/tests/test_directshow_consumer.cpp`, line 211
- **Why**: When `CLSID_SampleGrabber` filter creation fails, returning `2` causes CTest to fail on systems lacking `qedit.dll`, bypassing the `SKIP_RETURN_CODE 77` property set in `CMakeLists.txt`.
- **Suggestion**: Change line 211 in `desktop/windows/tests/test_directshow_consumer.cpp` from `return 2;` to `return 77;` so that missing DirectShow `SampleGrabber` COM filter registration is handled as a skipped test.

---

## 4. Verification Results

- **Commands Run**:
  ```powershell
  cmake -B build -S desktop -DBUILD_TESTING=ON
  cmake --build build --config Release
  ctest --test-dir build -C Release --output-on-failure
  ```
- **Results**:
  - `conformance-tests`: PASSED (0.02s)
  - `test_directshow_consumer`: FAILED (0.06s) — `Failed to create SampleGrabber filter.` (Returned code 2)
  - Overall CTest result: 1 failed out of 2.

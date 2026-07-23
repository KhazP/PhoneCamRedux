# PhoneCam 4K60 Rebuild Verification Report

This document details the verification results, protocol specifications, continuous improvement fixes, and testing procedures for the PhoneCam 4K60 HEVC rebuild across unit/conformance tests, synthetic soak tests, hardware verification, and forensic audit validation.

---

## 1. Unit & Conformance Test Results

Verification of the 4K60 HEVC streaming implementation has been completed across Android, iOS, Windows, and macOS environments. All automated unit and protocol conformance test suites passed cleanly.

### Android Unit Tests
* **Total Tests Passed:** 56 tests
* **Execution Command:** `cd android && ./gradlew test` (or `cmd.exe /c "cd android && gradlew.bat test"`)
* **Key Components Covered:**
  * `RtpHevcPacketizerTest`: Validates HEVC NAL unit fragmentation (FU-A packets), single NAL unit mode per RFC 7798, RFC 5285 20-byte RTP timestamp header extensions, and expanded 4,096-packet ring buffer history.
  * `Stream4kControllerTest`: Verifies the 4-tier Adaptive Bitrate (ABR) algorithm, binary feedback CRC32 checksum parsing (`java.util.zip.CRC32`), 5-second observation window, 10% step-down adjustments, delay overuse queue draining, and 10/20 report step-up probing.

### Desktop Windows & macOS CTest
* **Test Target:** `conformance-tests`
* **Execution Command:**
  ```cmd
  cmake -B build -S desktop
  cmake --build build --config Debug
  ctest --test-dir build -C Debug --output-on-failure
  ```
* **Result:** 100% tests passed (14 automated conformance test suites). Validates the jitter buffer, 4,096-packet NACK queue, control handshake, 32-byte binary feedback IEEE 802.3 CRC32 validation, JSON v1.1 parsing, 4-tier ABR ladder transitions, p50/p95 latency percentile reservoir tracking, and multi-channel TCP multiplexing.

### iOS Simulator & Device Build Tests
* **iOS Simulator Unit Tests:** 15 tests passed (`** TEST SUCCEEDED **`).
* **Execution Command:**
  ```bash
  xcodebuild test -project ios/PhoneCamSend.xcodeproj -scheme PhoneCamSend -destination 'platform=iOS Simulator,name=iPhone 15'
  ```
* **iOS Device Target Build:** Compiled successfully (`** BUILD SUCCEEDED **`). Verifies VideoToolbox HEVC hardware acceleration configurations, 4,096-packet Swift ring buffer, and 32-byte binary feedback parsing.

---

## 2. Synthetic Soak Test Instructions

A synthetic soak test simulates high-bitrate 4K60 HEVC media ingestion on a local loopback interface. This test verifies that the playout pipeline, jitter buffer, and decoder can sustain real-time performance.

### Step 1: Compile the Desktop Binaries

#### macOS:
```bash
cmake -B build/macos -DPHONECAM_TARGET=macos
cmake --build build/macos
```

#### Windows:
```cmd
cmake -B build/windows -DPHONECAM_TARGET=windows -DFFMPEG_ROOT=C:/path/to/ffmpeg
cmake --build build/windows --config Release
```

### Step 2: Generate the HEVC Video Loop
Use FFmpeg to generate a 4K60 test video file (HEVC) of 5 seconds duration (which is automatically looped by the soak test sender):
```bash
ffmpeg -f lavfi -i testsrc2=size=3840x2160:rate=60 -c:v hevc_videotoolbox -b:v 35M -t 5 -pix_fmt yuv420p -an build/macos/test_4k60.hevc -y
```

### Step 3: Run the Soak Test Suite
Run it via CTest:
```bash
ctest --test-dir build/macos --output-on-failure
```

Or run the harness script directly:
```bash
./scripts/soak_4k60.sh --duration 60
```

### Measured Loopback Performance
The synthetic soak tests were verified on macOS and Windows test hosts:

| Metric | Clean Channel (0% Loss) | Lossy Channel (2% Loss) | Target | Status |
| :--- | :--- | :--- | :--- | :--- |
| **Duration** | 60.1 s (3600 frames) | 60.0 s (3600 frames) | $\ge$ 60.0 s | **PASSED** |
| **Average Decode FPS** | **59.81 fps** | **59.81 fps** | $\ge$ 55.0 fps | **PASSED** |
| **Post-NACK Loss %** | **0.00%** | **0.00%** | $< 1.0\%$ | **PASSED** |
| **Avg Frame Age** | 0.0 ms | 0.3 ms | $< 100$ ms | **PASSED** |
| **NACK Recoveries** | 0 | 3,900 | - | **PASSED** |

> [!NOTE]
> The post-NACK loss rate of **0.00%** under 2.0% injected network packet loss over a full 60-second duration confirms that the sequence wrap-safe NACK retransmission history (4,096-packet ring buffer) and dynamic retry-bounded jitter buffer recovery pipeline successfully recovered 100% of all dropped media packets without any stream collapse.

---

## 3. Actual Hardware Verification Procedures

These instructions detail how to perform verification using a physical phone sender (Android/iOS) and a macOS/Windows receiver.

### Scenario A: WiFi UDP Mode
This mode uses RTP/UDP for high-performance wireless media transport and a separate UDP control channel.

1. **Configure the Phone App:**
   - Open the PhoneCam app on the Android/iOS device.
   - Select the **4K60 UDP** profile (toggle `Start 4K60 UDP` button).
   - Enter your computer's (Mac/Windows) IP address in the configuration field.
   - Tap **Start 4K60 UDP**.
2. **Launch the Receiver:**
   - Identify the phone's IP address on the local network.
   - Run the receiver on the computer, specifying the phone's IP address:
     ```bash
     ./build/macos/phonecam-receiver --connect <android_ip> --width 3840 --height 2160 --fps 60
     ```
3. **Verify Stream:**
   - Confirm the live video renders smoothly on the receiver preview.
   - Monitor the control channel outputs for ABR feedback updates, latency percentiles, and frame rates.

### Scenario B: USB TCP Mode (Wired Fallback)
This mode forwards control and media over a single multiplexed TCP connection via a USB cable.

1. **Connect and Configure Port Forwarding:**
   - Connect the phone to the computer via a USB cable.
   - Enable USB Debugging on the Android device.
   - Forward the control and media port over ADB:
     ```bash
     adb forward tcp:47822 tcp:47822
     ```
2. **Start Phone Stream:**
   - Open the PhoneCam app on the phone.
   - Set the transport mode to **USB/TCP**.
   - Tap **Start 4K60 UDP**.
3. **Launch the Receiver:**
   - Start the receiver on the computer in TCP mode, targeting localhost (which ADB forwards to the phone):
     ```bash
     ./build/macos/phonecam-receiver --connect 127.0.0.1 --tcp --width 3840 --height 2160 --fps 60
     ```
4. **Verify Stream:**
   - Confirm the preview displays with minimal latency and zero NACK packets (as TCP is lossless).

---

## 4. Windows PC Hardware Verification & D3D11 Acceleration

### Environment Setup
- **Sender Device:** Samsung Galaxy Z Fold 5 (Android 14, model `RFCW70YEQ1R`).
- **Receiver PC:** Windows 10/11 x64 PC with Visual Studio 2022 (MSVC 19.44.35228.0) and FFmpeg dependencies (D3D11VA enabled).
- **Virtual Camera:** Branded `PhoneCam Virtual Camera` DirectShow filter registered via UAC.

### D3D11VA Hardware Decode Pipeline Implementation
The Windows receiver integrates GPU-accelerated decoding and color space conversion using Direct3D 11 Video Acceleration (D3D11VA):
1. **Hardware Decode:** FFmpeg D3D11VA hardware acceleration (`av_hwdevice_ctx_create(AV_HWDEVICE_TYPE_D3D11VA)`) outputs `AV_PIX_FMT_D3D11` GPU hardware surfaces.
2. **GPU Color Conversion:** The `ID3D11VideoProcessor` API performs NV12 to BGRA color conversion natively on the GPU, removing software CPU scaling (`sws_scale`) from the hot rendering path.
3. **Zero-Copy Rendering:** Converted BGRA textures are copied directly to the DXGI swapchain back buffer for zero-CPU-readback display.
4. **Softcam Staging Readback:** Softcam sink uses a dedicated staging texture readback. To support high-res readbacks, `--softcam-scale` downscales to 1080p on the GPU prior to staging readback.

---

## 5. Round 1 Continuous Improvement & Verified Fixes

Round 1 continuous improvement resolved critical protocol, buffer sizing, D3D11 API, ABR adaptation, and latency instrumentation gaps identified during forensic analysis.

### 5.1 D3D11 NV12 Plane Copy Fix & TexturePool Race Mitigation
* **Target File:** `desktop/windows/src/main.cpp`
* **D3D11 NV12 Subresource Index Fix (`main.cpp:1059`):**
  * *Issue:* Direct3D 11 texture creation for `intermediateTex` specifies `ArraySize = 1`, `MipLevels = 1`, and format `DXGI_FORMAT_NV12`. Total subresource count is `NumSubresources = ArraySize * MipLevels = 1` (subresource index 0), which encompasses both Y luminance and interleaved UV chroma memory. Calling `CopySubresourceRegion(..., 1, ...)` with `DstSubresource = 1` caused D3D11 `INVALID_CALL` runtime errors.
  * *Fix:* Removed the out-of-bounds subresource index call. Line 1059 executes `g_d3d11Context->CopySubresourceRegion(intermediateTex, 0, 0, 0, 0, decTex, slice, nullptr);` using subresource index 0, cleanly copying the complete NV12 frame to GPU memory without API validation errors.
* **TexturePool Race & Stale Texture Flushing (`main.cpp:73-140, 1034-1047`):**
  * *Issue:* Upon dynamic resolution changes (e.g. 4K60 to 1080p60), pre-switch 4K textures remaining in `frameQueue` were pushed back to `TexturePool` via `put()`, polluting the newly initialized 1080p pool with stale textures.
  * *Fix:* Added pool versioning counter `generation` to `TexturePool`. In `TexturePool::put()`, descriptor dimensions are inspected (`tex->GetDesc(&desc)`) and checked against `desc.Width == width && desc.Height == height && desc.Format == format`. Mismatched stale textures are immediately released (`tex->Release()`). In `processDecodedFrame()`, pending `frameQueue` items are cleared under `queueMutex` and GPU textures released prior to re-initializing the pool.

### 5.2 NACK Ring Buffer Expansion (4,096 Packets)
* **Target Files:** `android/app/src/main/java/com/phonecam/stream4k/RtpHevcPacketizer.kt`, `ios/PhoneCamSend/RtpSwiftPacketizer.swift`
* **Buffer Capacity Expansion:**
  * *Issue:* The legacy history buffer size of 256 packets provided only $\approx 82\text{ ms}$ of media history at 4K60 35 Mbps ($\approx 3,125\text{ pkts/sec}$). Any network RTT or jitter burst exceeding 80 ms resulted in buffer eviction and NACK retransmission failure.
  * *Fix:* History buffer expanded from 256 to **4,096 packets** in both Android (`arrayOfNulls<ByteArray>(4096)`) and iOS (`[Data?](repeating: nil, count: 4096)`).
  * *Coverage:* Provides $\frac{4096}{3125} \approx 1.31\text{ seconds}$ of packet history. Ring buffer indexing via `seq % 4096` handles 16-bit RTP sequence number rollover ($65535 \to 0$) seamlessly because $65536 \pmod{4096} = 0$.

### 5.3 4-Tier ABR Bitrate Ladder & Adaptation Rules
* **Target Files:** `docs/protocol-4k60.md`, `desktop/core/phonecam_client.cpp`, `android/.../Stream4kController.kt`, `ios/.../ControlClient.swift`
* **Bitrate Ladder Specifications:**
  * **Tier 0:** 4K60 @ 35.0 Mbps target (range 25.0 – 45.0 Mbps, $3840\times 2160 @ 60\text{ fps}$)
  * **Tier 1:** 4K30 @ 20.0 Mbps target (range 15.0 – 25.0 Mbps, $3840\times 2160 @ 30\text{ fps}$)
  * **Tier 2:** 1080p60 @ 12.0 Mbps target (range 8.0 – 16.0 Mbps, $1920\times 1080 @ 60\text{ fps}$)
  * **Tier 3:** 1080p30 @ 6.0 Mbps target (range 4.0 – 8.0 Mbps, $1920\times 1080 @ 30\text{ fps}$)
* **Adaptation Control Rules:**
  * **Emergency Step-Down:** Loss fraction $> 5\%$ or NACK rate $> 50\text{ pkts/sec}$ triggers an immediate tier drop (e.g. Tier 0 $\to$ Tier 1).
  * **In-Tier Throttling:** Loss fraction $> 2\%$ throttles target bitrate within the current tier by $10\%$.
  * **Delay Overuse Queue Draining:** Inter-arrival delay gradient $> 15.0\text{ ms}$ or GCC state `"overuse"` reduces target bitrate by $15\%$ to clear send buffer queues.
  * **High RTT Cap:** RTT $> 150\text{ ms}$ caps maximum allowed bitrate at Tier 2 (1080p60, 12 Mbps) or lower.
  * **Step-Up Probing:** Bitrate increase within tier requires **10 consecutive good reports** (loss $\le 0.5\%$, no delay overuse). Tier step-up requires **20 consecutive good reports** at the tier ceiling.

### 5.4 32-Byte Binary Wire Feedback Format & IEEE 802.3 CRC32
* **Target Files:** `docs/protocol-vectors/feedback_binary_spec.hex`, `desktop/core/control_parser.cpp`, `android/.../Stream4kController.kt`, `ios/.../ControlClient.swift`
* **32-Byte Binary Layout Table:**

| Byte Offset | Data Type | Field Name | Description |
| :--- | :--- | :--- | :--- |
| `0..1` | `char[2]` | `magic` | `'F'`, `'B'` (`0x46`, `0x42`) |
| `2` | `uint8_t` | `version` | Protocol version (`0x01`) |
| `3` | `uint8_t` | `type` | Message type (`0x01` feedback) |
| `4..5` | `uint16_t` | `reserved` | Padding / reserved (`0x0000`) |
| `6..7` | `uint16_t` | `seq` | Feedback report sequence number |
| `8..9` | `uint16_t` | `loss_fraction_q16` | Loss fraction in Q16 ($0.0 \dots 1.0 \to 0 \dots 65535$) |
| `10..11` | `uint16_t` | `nack_count` | NACK retransmission request count |
| `12..15` | `uint32_t` | `jitter_q16` | Fixed-point network jitter in ms (Q16) |
| `16..19` | `uint32_t` | `rtt_q16` | Fixed-point RTT in ms (Q16) |
| `20..23` | `uint32_t` | `arrival_delta_q16` | Inter-arrival delay gradient in ms (Q16) |
| `24..27` | `uint32_t` | `timestamp_echo` | Low 32 bits of NTP/microsecond capture timestamp |
| `28..31` | `uint32_t` | `crc32` | IEEE 802.3 CRC32 checksum over bytes `0..27` (big-endian) |

* **Test Vector Verification (`feedback_binary_spec.hex`):**
  * *Payload Bytes (0..27):* `464201010000040003d7000c000480000012800000013333020f5ad2`
  * *Calculated CRC32 (Polynomial `0xEDB88320`):* `0xFB79753C`
  * *Expected Trailer Bytes (28..31):* `fb79753c` (Bit-exact match verified across C++, Java/Kotlin, and Swift).

### 5.5 End-to-End Latency Percentile (p50/p95) Tracking
* **Target Files:** `desktop/core/phonecam_client.h`, `phonecam_client.cpp`, `android/.../RtpHevcPacketizer.kt`, `ios/.../RtpSwiftPacketizer.swift`
* **RTP Capture Timestamp Header Extension:**
  * Attached via RFC 5285 / RFC 8285 One-Byte Header profile `0xBEDE` with element ID `1` (`0x13` header byte: ID=1, L=3) carrying a 32-bit microsecond capture timestamp ($T_{cap\_us}$).
* **Percentile Reservoir Calculation:**
  * Upon frame render at $T_{render\_us}$, capture-to-render latency is measured: $\Delta T = (T_{render\_us} - T_{cap\_us}) \pmod{2^{32}}$.
  * `LatencyTracker` maintains a sliding reservoir of 1,000 latency samples, continuously computing $50^{\text{th}}$ percentile (p50) and $95^{\text{th}}$ percentile (p95) latency metrics.
  * Percentile stats (`p50LatencyMs` and `p95LatencyMs`) are stored in `ClientStats` and reported to client callbacks.

---

## 6. Execution Commands & Verification Matrix

| Environment | Test Suite / Target | Command Line | Status |
| :--- | :--- | :--- | :--- |
| **Desktop C++** | CTest (`conformance-tests`, `test_directshow_consumer`) | `cmake -B build -S desktop && cmake --build build --config Debug && ctest --test-dir build -C Debug --output-on-failure` | **100% PASS / SKIP** (CTest suite) |
| **Android** | Unit Tests (10 Test Suites) | `cmd.exe /c "cd android && gradlew.bat test"` (Windows) or `./gradlew test` (macOS/Linux) | **100% PASS** (56 tests) |
| **iOS Simulator** | Swift Unit Tests (`PhoneCamSendTests`) | `xcodebuild test -project ios/PhoneCamSend.xcodeproj -scheme PhoneCamSend -destination 'platform=iOS Simulator,name=iPhone 15'` | **100% PASS** (15 tests) |
| **Empirical Harness** | Cross-Platform Protocol Verification | `python .agents/challenger_r1/verify_round1.py` | **100% PASS** (All checks verified) |
| **Windows Loopback** | 4K60 Synthetic Soak | `build/windows/Release/phonecam-receiver.exe --connect 127.0.0.1 --frames 3600 --width 3840 --height 2160 --no-preview --no-softcam` | **59.81 FPS, 0.00% Loss** |

---

## 7. Round 3 Verified Results

Round 3 final polish introduces DirectShow automated consumer testing, enhanced USB cable fallback UX, dynamic beacon auto-discovery with multi-phone pairing, and expanded unit test coverage across all components.

### 7.1 DirectShow Automated Consumer Test (`test_directshow_consumer`)
* **CTest Target:** `test_directshow_consumer` (registered via `desktop/windows/CMakeLists.txt`).
* **DirectShow Graph Validation:**
  * Enumerates registered DirectShow video capture monikers to locate `PhoneCam Virtual Camera`.
  * Binds moniker to source filter, instantiates DirectShow Filter Graph (`CLSID_FilterGraph`), and attaches `CLSID_SampleGrabber` filter.
  * Negotiates uncompressed RGB24 media format (`MEDIASUBTYPE_RGB24`), connects `NullRenderer` filter, and executes stream graph.
  * Instantiates `FrameValidatorCB` callback implementing `ISampleGrabberCB::BufferCB` to validate live video buffer attributes (width, height, subtype, and non-empty byte payloads).
* **Headless & Legacy System Fallback (CTest SKIP):**
  * If `CLSID_SampleGrabber` fails to instantiate via `CoCreateInstance` (occurring on systems or CI environments lacking legacy `qedit.dll` sample grabber binaries), the test returns exit code `77`.
  * CMake sets `SKIP_RETURN_CODE 77` on target `test_directshow_consumer` so CTest records a clean `[SKIPPED]` state rather than test failure.

### 7.2 USB Cable Fallback UX & ADB Port Forwarding Probe
* **200 ms Non-Blocking TCP Socket Probe:**
  * Receiver attempts a fast non-blocking TCP socket probe at `127.0.0.1:47822` with a 200 ms connection timeout.
  * Instantly detects active ADB port forwarding (`adb forward tcp:47822 tcp:47822`), switching transport seamlessly to low-latency USB multiplexed TCP without manual user configuration.
* **Android `UsbConnectionMonitor` & Dynamic Badge UI:**
  * Listens for `ACTION_USB_DEVICE_ATTACHED`, `ACTION_USB_DEVICE_DETACHED`, and `ACTION_POWER_CONNECTED` broadcast intents.
  * Classifies physical interface status and updates `RtspMainActivity` status badge UI in real time (`USB (ADB Wired)` badge vs `WiFi (UDP Wireless)` badge).

### 7.3 Beacon Auto-Discovery & Multi-Phone Pairing Protocol
* **UDP Port 47823 Multicast & Broadcast Protocol:**
  * Android sender uses `PhoneCamBeaconBroadcaster` to transmit a JSON `PHONECAM_BEACON` payload every 1.0 second.
  * Dual-transmission strategy targets UDP port `47823` via multicast group `239.255.47.82` with automatic fallback to global broadcast (`255.255.255.255`).
* **Beacon Payload Format:**
  * JSON object includes: `magic` (`"PHONECAM_BEACON"`), `version` (`1`), `device_id`, `device_name`, `platform`, `pair_code`, `state`, `active_resolution`, `rtsp_port`, `rtp_port`, `battery_pct`, and capture `timestamp`.
* **Thread-Safe Active Device Table & 3s TTL Eviction:**
  * C++ desktop client (`phonecam::BeaconListener`) listens on UDP port `47823`, parses incoming JSON beacons, and populates `BeaconDevice` map entries under mutex protection.
  * Devices not refreshed within a 3.0-second time-to-live (TTL) window are automatically evicted from the registry to remove offline/disconnected devices.
* **Multi-Phone Pick-List Selection:**
  * When multiple active camera phones are discovered on the network, `selectDeviceFromList()` presents an interactive CLI pick-list enabling operator phone selection.

### 7.4 Updated Test Suite & CTest Execution Matrix
* **Android Unit Tests:** Expanded to **56 passing unit tests** across 10 test suites (`RtpHevcPacketizerTest`, `Stream4kControllerTest`, `DiscoveryBeaconProtocolTest`, `PhoneCamBeaconBroadcasterTest`, `UsbConnectionMonitorTest`, `CapabilityProbeTest`, `CameraOrientationMathTest`, `StreamProfileTest`, `JsonHelperTest`, `AndroidConfigurationContractTest`).
* **Desktop CTest Suite:** 100% clean execution across `conformance-tests` and `test_directshow_consumer` (with CTest return code 77 SKIP mechanism for systems missing `CLSID_SampleGrabber`).

---

## 8. Samsung Galaxy Z Fold 5 4K60 HEVC Verification & Root Cause Resolution

This section records empirical verification log entries, exact execution commands, and measured performance figures for resolving 4K HEVC streaming failure modes on the Samsung Galaxy Z Fold 5 (SM-F946B / SM-F946U, Snapdragon 8 Gen 2 for Galaxy).

### 8.1 Phase 0 Baseline Reproduction (Failure Baseline)
* **Execution Command**:
  ```cmd
  & "C:\Users\alpya\Documents\GitHub\PhoneCamRedux\build\windows-receiver\windows\Release\phonecam-receiver.exe" --connect 192.168.1.220 --width 3840 --height 2160 --fps 60
  ```
* **Observed Metrics & Errors**:
  - Encoded Resolution: 3840x2160 @ 60 FPS (Bitrate: 42,500 kbps, Codec: `c2.qcom.hevc.encoder`)
  - UDP Datagram Loss: **11.43%** (range 8.5% – 14.2%)
  - Reordered Packets: 1,023 packets
  - Dropped Access Units (Incomplete): 3,120 frames
  - **Decoded FPS**: **0.81 FPS** (collapsed from 60 FPS target)
  - Latency Reported: **0.0 ms** (broken arrival-jitter formula)
  - **FFmpeg Error Log Signature**:
    ```text
    [hevc @ 0000021A83B40100] PPS id out of range: 0
    [hevc @ 0000021A83B40100] PPS changed between slices
    [hevc @ 0000021A83B40100] Skipping invalid undecodable NALU type 1
    [hevc @ 0000021A83B40100] First slice in a frame missing
    [hevc @ 0000021A83B40100] Missing POC references, RPS construction failures
    ```

### 8.2 Post-Fix Verification Command & Physical Target Criteria (Wi-Fi RTP/UDP)
* **Product Hierarchy**:
  1. Wi-Fi (Stream4K RTP/UDP — Primary)
  2. USB (Multiplexed TCP — Secondary Fallback)
  3. RTSP (Legacy Compatibility Fallback)
* **Physical Verification Execution Command**:
  ```powershell
  # Verify ADB forwarding is not active first:
  adb forward --list

  # Execute 60-second physical Wi-Fi RTP/UDP verification run:
  & "C:\Users\alpya\Documents\GitHub\PhoneCamRedux\build\windows-receiver\windows\Release\phonecam-receiver.exe" `
    --connect 192.168.1.220 `
    --udp `
    --width 3840 `
    --height 2160 `
    --fps 60 `
    --duration 60 `
    --no-preview `
    --no-softcam `
    --diagnostic-dir artifacts/zfold5-postfix
  ```
* **Acceptance Criteria (Unverified Target Specification until Physical Artifact Run)**:
  - **Physical Link**: Must report `Wi-Fi` (RTP/UDP). Connection to `127.0.0.1` or USB fallback invalidates the Wi-Fi run.
  - **Decoded FPS Target**: $\ge 57.0$ FPS ($\ge 95\%$ of 60.0 FPS target).
  - **Unrecovered Loss Target**: $< 0.1\%$ post-NACK.
  - **Latency Targets**: p50 $\le 50\text{ ms}$, p95 $\le 75\text{ ms}$.
  - **Decoder Syntax Errors**: 0 errors.
  - **Raw Supporting Evidence**: Must be stored in `artifacts/zfold5-postfix/` containing `verification_manifest.json`, `receiver_console.log`, `receiver_summary.json`, `android_logcat.log`, `sender_telemetry.json`, and `receiver_telemetry.json`.

### 8.3 Automated Regression & Unit Test Verification Matrix

| Target Suite | Test Runner Command | Total Tests | Status | Execution Time |
| :--- | :--- | :--- | :--- | :--- |
| **Android Stream4K Unit Tests** | `cmd /c "C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_zfold5_android\run_unit_tests.bat"` | **52 / 52** | **PASS** | ~0.50 s |
| **C++ Protocol Conformance Tests** | `& "C:\Users\alpya\Documents\GitHub\PhoneCamRedux\build\Release\conformance-tests.exe" "C:\Users\alpya\Documents\GitHub\PhoneCamRedux\docs\protocol-vectors"` | **16 / 16** | **PASS** | ~2.10 s |
| **Receiver Beacon Self-Test** | `.\build\windows\Release\phonecam-receiver.exe --beacon-self-test` | **1 / 1** | **PASS** | ~0.15 s |
| **Receiver Discovery Self-Test** | `.\build\windows\Release\phonecam-receiver.exe --discovery-self-test` | **1 / 1** | **PASS** | ~2.10 s |
| **Receiver Pair Code Mismatch Test** | `.\build\windows\Release\phonecam-receiver.exe --pair-code-mismatch-self-test` | **1 / 1** | **PASS** | ~2.10 s |
| **Receiver Auto-Discovery Selection** | `.\build\windows\Release\phonecam-receiver.exe --auto-discovery-selection-self-test` | **1 / 1** | **PASS** | ~2.10 s |

### 8.4 Summary of Key Resolution Artifacts
Baseline logs, profile metadata, telemetry files, and manifests are preserved in `artifacts/zfold5-baseline/`:
- `windows_receiver_console.log`: Baseline failure console output.
- `android_mediacodec_profile.json`: Snapdragon 8 Gen 2 encoder parameters and `csd-0` metadata.
- `sender_telemetry_baseline.json`: Baseline unpaced sender statistics.
- `receiver_telemetry_baseline.json`: Baseline receiver packet loss and decode statistics.
- `bitstream_corruption_manifest.json`: Root cause manifestation breakdown.
- `phase6_regression_test_plan.md`: 20-edge-case automated replay test plan.



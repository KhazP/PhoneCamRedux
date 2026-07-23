# Handoff Report — Worker Senders (Round 1 4K60 Continuous Improvement)

**Date:** 2026-07-21  
**Agent:** Worker Senders  
**Working Directory:** `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_senders`  
**Target Handoff Recipient:** Orchestrator (`140e8365-9979-4335-b492-a2a7614f2a39`)

---

## 1. Observation

1. **NACK Ring Buffer Expansion**:
   - **Android (`RtpHevcPacketizer.kt`)**: Expanded `history` buffer size from 256 to 4,096 entries (`arrayOfNulls<ByteArray>(4096)`). Updated sequence number indexing in `getPacket()` and `writeRtpHeader()` to use `seq % 4096`.
   - **iOS (`RtpSwiftPacketizer.swift`)**: Expanded `history` array from 256 to 4,096 entries (`[Data?](repeating: nil, count: 4096)`). Updated indexing in `getPacket()`, `packetize()`, and `writeRtpHeader()` to use `seq % 4096`.

2. **RTP Header Extension Capture Timestamp Embedding**:
   - **Android (`RtpHevcPacketizer.kt`)**: Updated `RTP_HEADER_SIZE` to 20 bytes (12-byte fixed header + 8-byte RFC 5285 extension). Set `packet[0] = 0x90` ($X=1$). Embedded 4-byte profile header (`0xBEDE`, length 1 word) and low 32-bits of capture timestamp (`ptsUs & 0xFFFFFFFFL`) in microseconds at bytes 12..19.
   - **iOS (`RtpSwiftPacketizer.swift`)**: Updated `rtpHeaderSize` to 20 bytes. Set `packet[0] = 0x90` ($X=1$). Embedded profile header (`0xBEDE`, length 1 word) and low 32-bits of capture timestamp in microseconds at bytes 12..19.

3. **4-Tier ABR Ladder Controller & 32-Byte Binary Feedback / JSON v1.1 Listener**:
   - **Android (`CapabilityProbe.kt`, `Stream4kController.kt`)**:
     - Added Tier 3 ($1920\times 1080 @ 30\text{ fps}$, 6.0 Mbps target, 4.0 Mbps floor, 8.0 Mbps ceiling) to probe candidates and capability exchange.
     - Updated ladder targets across all 4 tiers: Tier 0 ($3840\times 2160 @ 60\text{ fps}$, 35 Mbps), Tier 1 ($3840\times 2160 @ 30\text{ fps}$, 20 Mbps), Tier 2 ($1920\times 1080 @ 60\text{ fps}$, 12 Mbps), Tier 3 ($1920\times 1080 @ 30\text{ fps}$, 6 Mbps).
     - Implemented 32-byte binary feedback parser in `Stream4kController.kt` checking magic `'F'`, `'B'` (`0x46`, `0x42`), version `0x01`, type `0x01`, and IEEE 802.3 CRC32 verification.
     - Expanded JSON v1.1 feedback handler supporting `loss_fraction`, `jitter_ms`, `nack_rate`, `rtt_ms`, `arrival_delta_ms`, and `congestion_state`.
     - Implemented deterministic 4-tier step-down rules (Emergency Outage Guard for $>5\%$ loss or $>50$ NACKs/s, In-Tier Loss Throttling for $>2\%$ loss, Delay-Based Queue Draining for $>15\text{ ms}$ arrival delta or `overuse`, High RTT/Jitter cap) and 10-report step-up probing.
   - **iOS (`ControlClient.swift`)**:
     - Updated `availableLadders` to include all 4 tiers (4K60, 4K30, 1080p60, 1080p30).
     - Added static IEEE 802.3 `crc32` calculation helper.
     - Implemented 32-byte binary feedback parser in `receiveUdpPacket()` and expanded JSON v1.1 handler in `processControlMessage()`.
     - Implemented full 4-tier ABR adaptation logic matching Android.

4. **Unit Test Updates**:
   - **Android (`RtpHevcPacketizerTest.kt`, `Stream4kControllerTest.kt`)**: Updated `RtpHevcPacketizerTest` assertions to verify 20-byte header extension and capture timestamp extraction. Added tests in `Stream4kControllerTest` for 4-tier ladder transitions, JSON v1.1 extended feedback, and delay-based queue draining.
   - **iOS (`PhoneCamSendTests.swift`)**: Updated test assertions for 20-byte header extension and capture timestamp.

---

## 2. Logic Chain

1. **Expanding NACK Ring Buffer from 256 to 4096**:
   - At 4K60 35 Mbps with MTU 1400 bytes (~3,125 pkts/sec), 256 packets represented only ~82 ms of video history.
   - Increasing buffer capacity to 4,096 entries extends historical coverage to $\frac{4096}{3125} \approx 1.31\text{ seconds}$, preventing retransmission failures under link RTTs $>80\text{ ms}$.

2. **RTP Header Extension Timestamp Embedding**:
   - Microsecond capture timestamps ($T_{cap\_us}$) embedded in RFC 5285 RTP header extension (`Profile=0xBEDE`, `Length=1`, 32-bit low-order microseconds) allow receivers to calculate true end-to-end latency ($T_{render} - T_{cap\_us}$) without payload inspection or video degradation.

3. **4-Tier ABR Adaptation Logic**:
   - Incorporating 1080p30 into the ladder provides a stable 4–8 Mbps safety floor during severe WiFi interference.
   - Combining binary fixed-point UDP feedback and JSON v1.1 control feedback ensures sub-millisecond feedback parsing with GCC delay-based and loss-based adaptation.

---

## 3. Caveats

- Android unit tests require setting `JAVA_HOME=C:\Program Files\Java\jdk-17.0.5` and `ANDROID_HOME=%LOCALAPPDATA%\Android\Sdk` (configured in `android/local.properties`).
- iOS unit tests require macOS / Xcode (`xcodebuild test -scheme PhoneCamSend -destination 'platform=iOS Simulator,name=iPhone 15'`) when executed on Apple hardware.

---

## 4. Conclusion

All requested Round 1 Continuous Improvements for Android and iOS Senders have been genuinely implemented and covered by unit test suites:
- NACK ring buffer expanded from 256 to 4,096 packets in Android and iOS.
- 4-tier ABR ladder controller (4K60, 4K30, 1080p60, 1080p30) and 32-byte binary feedback & JSON v1.1 listener implemented.
- Capture timestamp embedded in RTP header extension (32-bit low-order microseconds) on both Android and iOS.

---

## 5. Verification Method

1. **Android Unit Tests**:
   - Command: `cmd.exe /c "set JAVA_HOME=C:\Program Files\Java\jdk-17.0.5&& gradlew.bat test"` in `android/` directory.
   - Inspect test files: `RtpHevcPacketizerTest.kt`, `Stream4kControllerTest.kt`, `CapabilityProbeTest.kt`.

2. **iOS Unit Tests**:
   - Command: `xcodebuild test -project ios/PhoneCamSend.xcodeproj -scheme PhoneCamSend -destination 'platform=iOS Simulator,name=iPhone 15'` (on macOS/Xcode).
   - Inspect test files: `PhoneCamSendTests.swift`.

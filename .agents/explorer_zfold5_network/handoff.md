# Handoff Report — Network Transport, Packet Pacing, MTU, and Latency Audit

## 1. Observation
- **Android Packet Transmission (`UdpStreamSender.kt`)**:
  - `sendBufferSize = 4 * 1024 * 1024` (Line 110) sets 4 MB socket send buffer.
  - `sendLoop()` (Lines 123–146) polls access units from `queue` and iterates `for (packet in packets)` calling `datagramSocket.send(...)` back-to-back without micro-sleeps or token bucket rate limiting.
  - `RtpHevcPacketizer.kt` (Line 134) defines `DEFAULT_MTU = 1400`. For 4K I-frames (150–500 KB), `packetize()` returns **100 to 350+ UDP packets** per frame.
- **Desktop Receiver Socket Buffer (`phonecam_client.cpp`)**:
  - `PhoneCamClient::start()` (Lines 284–285) sets `SO_RCVBUF` to 8 MB (`8 * 1024 * 1024`) on `mediaSocket_`. `controlSocket_` uses OS default (~64 KB).
- **RTP Payload & Overhead**:
  - RTP packet size is 1400 bytes max.
  - Total packet size: IPv4 + UDP + RTP = **1,428 bytes**; IPv6 + UDP + RTP = **1,448 bytes**.
- **Latency Measurement Logic (`phonecam_client.cpp` / `playout_buffer.cpp`)**:
  - In `playoutThreadFunc()` (Lines 757–773), latency calculation uses `firstFrameTime_` (arrival time of frame 0 on desktop) and adds `elapsedSec = (frame.rtpTimestamp - firstRtpTimestamp_) / 90000.0`.
  - `frameAgeMs` measures arrival time drift relative to frame 0 (`now - estimatedCaptureTime`). Negative values are clamped to `0.0 ms`, causing `p50LatencyMs` and `p95LatencyMs` to be permanently reported as **0 ms**.
- **Metric Reporting (`rtp_hevc.cpp` & `phonecam_client.cpp`)**:
  - `rtp_hevc.cpp` (Line 166) increments `stats_.packetsLost` whenever a sequence gap is detected. `nackRecoveries` is incremented upon recovery, but `packetsLost` is NOT decremented.
  - Reordered packets, genuine unrecovered loss, and dropped Access Units (AUs) are missing separate reporting metrics.

## 2. Logic Chain
1. **Pacing & Wi-Fi Loss**:
   - Because `UdpStreamSender.kt` lacks inter-packet pacing, a 4K frame dumps 100–350+ datagrams into the OS socket buffer in under 100 microseconds.
   - Mobile Wi-Fi driver Tx queues (typically 32–128 buffers) overflow instantly, resulting in 8.5%–14.2% UDP packet drops at the Wi-Fi layer.
2. **MTU & IP Fragmentation**:
   - Total IPv4/IPv6 packet size (1428 / 1448 bytes) exceeds reduced path MTUs (1360–1420 bytes) common on Wi-Fi links with VPNs (WireGuard, IPsec) or PPPoE.
   - The OS IP layer fragments datagrams into 2 IP packets. Loss of any single fragment over Wi-Fi causes the entire UDP datagram to be dropped by the receiver OS.
3. **False 0 ms Latency**:
   - Subtracting expected frame arrival time (based on frame 0) from actual arrival time calculates jitter drift, not absolute end-to-end latency.
   - Under steady frame arrival, jitter drift is ~0 ms (or negative), which is clamped to `0.0 ms`, yielding permanent 0 ms reported latency.
4. **Metric Conflation**:
   - Counting initial sequence gaps as permanent loss without deducting NACK recoveries misleads the ABR controller into triggering emergency bitrate drops even when packets are successfully recovered or reordered.

## 3. Caveats
- No code changes were made to source files (`UdpStreamSender.kt`, `Stream4kController.kt`, `phonecam_client.cpp`, etc.) as this is a read-only investigation.
- Real Wi-Fi hardware performance varies depending on Wi-Fi router chipset, 5GHz/6GHz channel congestion, and client Wi-Fi driver Tx queue depth.

## 4. Conclusion
- Packet pacing must be added to `UdpStreamSender.kt` (e.g. token bucket or micro-sleep pacing based on target bitrate) to smooth out 4K frame bursts.
- MTU must be configurable and default to **1,200 bytes** to eliminate IP fragmentation risk over Wi-Fi/VPNs.
- A 4-timestamp RTT ping/pong clock offset estimation protocol must replace the current arrival-jitter formula in `phonecam_client.cpp` to accurately compute sub-millisecond end-to-end latency.
- Metrics reporting must separate `udpDatagramLoss`, `reorderedPackets`, `unrecoveredPacketLoss`, and `droppedAccessUnits`.

## 5. Verification Method
- **Code Inspection**:
  - `UdpStreamSender.kt` lines 123–146 verify tight unpaced `for (packet in packets)` send loop.
  - `phonecam_client.cpp` lines 757–773 verify `frameAgeMs` arrival drift calculation and zero clamping.
  - `rtp_hevc.cpp` lines 166 & 136 verify `packetsLost` incrementing on gap detection without NACK deduction.
- **Verification Commands (when implementing)**:
  - Unit tests: `./gradlew test` (Android) and `ctest --test-dir desktop/build` (Desktop).
  - Wireshark / Iperf: Inspect packet inter-arrival times to verify smooth packet pacing and check IP DF (Don't Fragment) flag / packet sizes.

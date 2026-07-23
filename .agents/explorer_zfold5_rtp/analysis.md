# Comprehensive Audit of RFC 7798 RTP Packetization & Transmission Bugs

**Date**: 2026-07-21  
**Target Files**:
- `android/app/src/main/java/com/phonecam/stream4k/RtpHevcPacketizer.kt`
- `android/app/src/main/java/com/phonecam/stream4k/UdpStreamSender.kt`
- `android/app/src/main/java/com/phonecam/stream4k/Stream4kController.kt`

---

## Executive Summary

An audit of the Android HEVC (H.265) RTP packetization and streaming implementation was conducted against RFC 7798, RFC 3550, and RFC 5285.

While core NAL unit fragmentation (FU-A type 49) and Marker Bit logic are structurally implemented, **multiple critical bugs were identified that cause RTP packet corruption, decoding failures in standard receivers, thread race conditions, crash vulnerabilities during NACK processing, and network IP fragmentation.**

---

## Audit Task Findings

### Task 1: Audit RFC 7798 NAL Unit Headers & Fragmentation Unit (FU) Headers

#### 1.1 CRITICAL: RTP Header Extension Protocol Violation (RFC 3550 / RFC 5285 / RFC 7798)
- **Location**: `RtpHevcPacketizer.kt:107-131`, `137`
- **Description**: 
  `writeRtpHeader` sets bit `X=1` in RTP Byte 0 (`0x90`), forcing `RTP_HEADER_SIZE = 20` bytes by adding 8 bytes of pseudo-extension header (`0xBE 0xDE 0x00 0x01` + 4 bytes of microsecond timestamp `ptsUs`).
- **Mechanism & Impact**:
  1. Standard RTP depacketizers (e.g. GStreamer `rtphevcdepay`, ffmpeg, WebRTC, RTSP clients) expecting standard 12-byte RTP headers (`X=0`) will read bytes 12..19 as part of the HEVC payload (prepending `0xBE 0xDE 0x00 0x01 ...` to single NAL unit headers or FU payload headers), causing **100% HEVC bitstream corruption**.
  2. Decoders that *do* support RFC 5285 extensions inspect Byte 16 as an extension element header (`ID | len`). In RFC 5285 (as verified in protocol vector `RtpHevcPacketizerTest.kt:329` `testR1ConformanceRtpTimestampExt`), Byte 16 is expected to be `0x13` (ID 1, length 3). However, `RtpHevcPacketizer` writes raw `(ptsUs shr 24).toByte()` directly into Byte 16 without formatting an RFC 5285 extension element header, causing extension header parsing failures or crashes.

#### 1.2 HIGH: Destructive Trimming of Trailing Zeros from Valid NAL Units
- **Location**: `RtpHevcPacketizer.kt:180-187` (`addTrimmed`)
- **Description**: 
  `splitAnnexB` uses `addTrimmed`, which iterates backward from the end of each parsed NAL unit and strips ALL trailing `0x00` bytes (`while (trimmedEnd > start && data[trimmedEnd - 1] == 0.toByte()) trimmedEnd--`).
- **Mechanism & Impact**: 
  If a NAL unit payload legitimately ends with zero bytes (such as CABAC zero padding words `cabac_zero_word`, slice alignment bytes, or parameter set trailing data), `addTrimmed` truncates valid bytes from the end of the NAL unit, corrupting HEVC slice payloads or invalidating parameter set checksums.

#### 1.3 MEDIUM: Parameter Set (VPS/SPS/PPS) Over-Deduplication
- **Location**: `RtpHevcPacketizer.kt:40-57` (`packetize`)
- **Description**: 
  When iterating through `rawNals`, `packetize()` processes parameter sets in reverse order and retains ONLY the last occurrence of VPS (32), SPS (33), and PPS (34) per Access Unit.
- **Mechanism & Impact**: 
  If an Access Unit contains multiple distinct SPS or PPS NAL units (e.g., primary SPS + active sub-layer SPS, or distinct PPS for multi-slice encoding), all but the last parameter set are silently discarded.

---

### Task 2: Audit Marker Bit (M) Logic

#### 2.1 Compliance Status: PASSED
- **Location**: `RtpHevcPacketizer.kt:67-70`
- **Observation**:
  `writeRtpHeader` sets `packet[1] = PAYLOAD_TYPE` (M=0) for all created packets.
  At the end of `packetize()`, bit 7 (Marker bit M) is explicitly set on the final packet of the returned list:
  ```kotlin
  val last = packets[packets.size - 1]
  last[1] = (last[1].toInt() or 0x80).toByte()
  ```
- **Analysis**:
  Per RFC 7798 Section 4.1, the Marker bit M MUST be set ONLY on the final RTP packet of a complete Access Unit (frame). All preceding packets (such as VPS/SPS/PPS or early FU fragments) have M=0. The current implementation strictly complies with this requirement.

---

### Task 3: Audit RTP Timestamps (90 kHz Clock & Microsecond PTS Conversion)

#### 3.1 Compliance Status: PASSED (with Minor Precision Improvement)
- **Location**: `RtpHevcPacketizer.kt:33`, `114-117`
- **Observation**:
  ```kotlin
  val timestamp = ptsUs * RTP_CLOCK_HZ / 1_000_000L
  ```
  - `RTP_CLOCK_HZ = 90_000L` matches RFC 7798 (90 kHz clock rate).
  - Microsecond conversion scale `90,000 / 1,000,000` (0.09 ticks/us) is correct.
  - `ptsUs * 90_000L` uses 64-bit Long arithmetic, preventing overflow for >3000 years of system uptime.
  - 32-bit unsigned wrapping per RFC 3550 occurs naturally via byte truncation `(timestamp shr 24).toByte()`, etc.
  - All RTP packets derived from the same Access Unit share the identical timestamp.
- **Minor Flaw (1-Tick Rounding Jitter)**:
  Truncating integer division (`/ 1_000_000L`) causes a 1-tick rounding error on 60 fps frames (16,666 us * 90 / 1000 = 1499.94 -> truncates to 1499 ticks instead of 1500). Using `(ptsUs * 9 + 50) / 100` or `Math.round(ptsUs * 0.09)` eliminates this 1-tick jitter.

---

### Task 4: Audit RTP Sequence Numbers & NACK Retransmission History Buffer

#### 4.1 HIGH: `ArrayIndexOutOfBoundsException` Crash on Negative Sequence Numbers
- **Location**: `RtpHevcPacketizer.kt:21-25` (`getPacket`)
- **Description**: 
  `val packet = history[seq % 4096] ?: return null`
- **Mechanism & Impact**: 
  In Kotlin/Java, `%` is the remainder operator. If a NACK request contains a negative sequence number (due to signed integer conversion in receiver feedback or malformed packets), `seq % 4096` evaluates to a negative index, throwing `ArrayIndexOutOfBoundsException` and crashing the UDP control listener thread (`PhoneCam4kControl`).
- **Fix**: Use `(seq and 0xFFFF) % 4096` or `seq and 0xFFF`.

#### 4.2 HIGH: Retransmission Buffer Memory Visibility / Thread Safety Deficit
- **Location**: `RtpHevcPacketizer.kt:19`, `UdpStreamSender.kt:70-84`, `Stream4kController.kt:530-540`
- **Description**: 
  `history` is defined as `arrayOfNulls<ByteArray>(4096)` without thread synchronization or memory barriers.
- **Mechanism & Impact**: 
  `writeRtpHeader` writes packets into `history` on the UDP sender thread (`PhoneCam4kSender`), while `retransmitPacket` reads `history` concurrently on the UDP control thread (`PhoneCam4kControl`). Without `@Volatile` array elements or `synchronized` protection, thread context switches can result in reading stale/null references or partially written byte arrays, leading to failed retransmissions or data corruption.

#### 4.3 MEDIUM: Fixed Initial Sequence Number (RFC 3550 Violation)
- **Location**: `RtpHevcPacketizer.kt:16` (`initialSequenceNumber: Int = 0x1F00`)
- **Description**: 
  `initialSequenceNumber` is hardcoded to `0x1F00` (8064) rather than a cryptographically random 16-bit integer as mandated by RFC 3550 Section 5.1.

#### 4.4 History Buffer Depth Assessment
- **Capacity**: 4,096 packets.
- **Depth Math**: At 4K60 35 Mbps with MTU 1400 (~3,125 packets/sec), 4096 packets holds **~1.31 seconds** of video history. At MTU 1200 (~3,645 packets/sec), 4096 packets holds **~1.12 seconds**.
- **Assessment**: 1.1 - 1.3 seconds is sufficient depth for typical low-latency local Wi-Fi streaming (RTT < 100 ms). Sequence number wrap validation in `getPacket` (`packetSeq == seq`) correctly rejects overwritten slots when wrap-around occurs.

---

### Task 5: Check Safe Configurable RTP Payload Size (1200 vs 1400 bytes) & MTU Overhead

#### 5.1 HIGH: Hardcoded 1400 MTU Causing IP Fragmentation
- **Location**: `RtpHevcPacketizer.kt:134` (`DEFAULT_MTU = 1400`), `UdpStreamSender.kt:20`, `Stream4kController.kt:109`
- **Description**: 
  `UdpStreamSender` and `Stream4kController` instantiate `RtpHevcPacketizer` without specifying MTU, defaulting to 1400 bytes.
- **MTU Overhead Calculation**:
  - Ethernet MTU = 1500 bytes.
  - Standard RTP packet payload size when `mtu = 1400`: 1400 bytes.
  - IPv4 Header (20B) + UDP Header (8B) + RTP Packet (1400B) = **1428 bytes** (fits IPv4 1500 MTU).
  - IPv6 Header (40B) + UDP Header (8B) + RTP Packet (1400B) = **1448 bytes** (fits IPv6 1500 MTU).
  - **VPN / Wi-Fi Encapsulation**: Tailscale / WireGuard / IPsec add 60-80 bytes. Total packet size = `1400 + 8 + 40 + 80 = 1528 bytes` (**EXCEEDS 1500 MTU limit**).
- **Mechanism & Impact**: 
  When total packet size exceeds link MTU, IP layer fragmentation occurs. In UDP video streaming, if any 1 IP fragment is dropped, the OS network stack drops the entire UDP datagram, triggering stream corruption and severe frame drop rates.
- **Recommendation**: 
  Lower `DEFAULT_MTU` to **1200 bytes** (or expose MTU as a configurable property in `Stream4kController`). A 1200-byte MTU produces total UDP datagrams of ~1248 bytes, cleanly avoiding IP fragmentation across IPv6, Wi-Fi, and VPN tunnels.

---

## Summary Table of Identified Bugs

| Bug ID | Severity | Category | Description | File & Line |
|---|---|---|---|---|
| **BUG-01** | CRITICAL | Protocol / RFC 3550 | 8-byte malformed extension header prepended to all RTP packets (`X=1`, `RTP_HEADER_SIZE=20`), corrupting HEVC stream for standard decoders. | `RtpHevcPacketizer.kt:107-131` |
| **BUG-02** | HIGH | Bitstream Corruption | `addTrimmed` blindly strips all trailing `0x00` bytes from NAL units, truncating valid CABAC zero padding words and parameter set data. | `RtpHevcPacketizer.kt:180-187` |
| **BUG-03** | HIGH | Crash / Robustness | `seq % 4096` in `getPacket` throws `ArrayIndexOutOfBoundsException` on negative sequence numbers in NACK packets, crashing control thread. | `RtpHevcPacketizer.kt:21-25` |
| **BUG-04** | HIGH | Thread Safety | `history` array accessed concurrently by sender and control threads without synchronization or volatile access. | `RtpHevcPacketizer.kt:19`, `UdpStreamSender.kt:71` |
| **BUG-05** | HIGH | Network / MTU | Hardcoded MTU 1400 causes IP fragmentation over VPN tunnels, Wi-Fi caps, and custom network links. | `RtpHevcPacketizer.kt:134`, `Stream4kController.kt:109` |
| **BUG-06** | MEDIUM | Stream Integrity | Over-deduplication of VPS/SPS/PPS drops multiple parameter sets of the same NAL type in an Access Unit. | `RtpHevcPacketizer.kt:40-57` |
| **BUG-07** | MEDIUM | Protocol / RFC 3550 | Initial sequence number is fixed to `0x1F00` instead of randomized. | `RtpHevcPacketizer.kt:16` |

---

## Proposed Remediation Code Snippets

### Fix 1: Standard 12-Byte RTP Header (Remove Malformed Extension Header)
```kotlin
// In RtpHevcPacketizer.kt
companion object {
    const val DEFAULT_MTU = 1200 // Lowered from 1400 to prevent IP fragmentation
    const val PAYLOAD_TYPE = 96
    const val RTP_HEADER_SIZE = 12 // Standard 12-byte header
    ...
}

private fun writeRtpHeader(packet: ByteArray, timestamp: Long) {
    packet[0] = 0x80.toByte() // V=2, P=0, X=0, CC=0
    packet[1] = PAYLOAD_TYPE.toByte()
    packet[2] = (sequenceNumber shr 8).toByte()
    packet[3] = (sequenceNumber and 0xFF).toByte()
    synchronized(history) {
        history[sequenceNumber % 4096] = packet
    }
    sequenceNumber = (sequenceNumber + 1) and 0xFFFF
    packet[4] = (timestamp shr 24).toByte()
    packet[5] = (timestamp shr 16).toByte()
    packet[6] = (timestamp shr 8).toByte()
    packet[7] = timestamp.toByte()
    packet[8] = (ssrc shr 24).toByte()
    packet[9] = (ssrc shr 16).toByte()
    packet[10] = (ssrc shr 8).toByte()
    packet[11] = ssrc.toByte()
}
```

### Fix 2: Safe Sequence Number Lookup & Thread-Safe History
```kotlin
fun getPacket(seq: Int): ByteArray? {
    val index = (seq and 0xFFFF) % 4096
    val packet = synchronized(history) { history[index] } ?: return null
    val packetSeq = ((packet[2].toInt() and 0xFF) shl 8) or (packet[3].toInt() and 0xFF)
    return if (packetSeq == (seq and 0xFFFF)) packet else null
}
```

### Fix 3: Proper Annex-B Parsing Without Trimming NAL Data
```kotlin
private fun addTrimmed(nals: MutableList<ByteArray>, data: ByteArray, start: Int, end: Int) {
    if (end > start) {
        nals.add(data.copyOfRange(start, end))
    }
}
```

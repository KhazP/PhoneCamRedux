# Glass-to-Glass Latency Measurement & Telemetry Methodology

This document defines the official methodology owned by the **Benchmark & Tooling Engineer** for measuring glass-to-glass (end-to-end) latency and network impairment resilience in PhoneCamRedux.

---

## 1. Overview of Glass-to-Glass Latency

Glass-to-glass latency ($L_{g2g}$) is defined as the total elapsed time from light entering the phone camera lens (photons hitting sensor) until the decoded video frame is rendered to screen or published to the virtual camera stream.

$$L_{g2g} = T_{\text{render}} - T_{\text{sensor\_capture}}$$

### Latency Stage Breakdown

$$L_{g2g} = \Delta t_{\text{sensor}} + \Delta t_{\text{encode}} + \Delta t_{\text{pacing}} + \Delta t_{\text{network}} + \Delta t_{\text{depack}} + \Delta t_{\text{decode}} + \Delta t_{\text{render}}$$

1. **$\Delta t_{\text{sensor}}$ (Camera Sensor & ISP)**: Capture readout time, ISP demosaicing, and YUV transfer to encoder buffer (~5–10 ms).
2. **$\Delta t_{\text{encode}}$ (Hardware Encoder)**: MediaCodec (Android) or VideoToolbox (iOS) HEVC frame encoding (~3–8 ms at 4K60).
3. **$\Delta t_{\text{pacing}}$ (RTP Packetizer & Pacing Queue)**: RFC 7798 fragmentation and token bucket rate limiting (~0.5–2 ms).
4. **$\Delta t_{\text{network}}$ (Network Transit & Retransmission)**: Wi-Fi transmission time, AP queuing, and optional NACK retransmission (~2–25 ms depending on link).
5. **$\Delta t_{\text{depack}}$ (Playout Jitter Buffer)**: Reassembly of FUs, sequence ordering, and bounded jitter compensation (~2–15 ms).
6. **$\Delta t_{\text{decode}}$ (Hardware Decoder)**: D3D11VA (Windows) or VideoToolbox (macOS) GPU decode time (~2–6 ms at 4K60).
7. **$\Delta t_{\text{render}}$ (Presentation & Softcam Allocation)**: D3D11 swapchain display presentation or Virtual Camera buffer copy (~1–4 ms).

---

## 2. Measurement Techniques

### Technique A: RTT Ping-Pong Clock Offset Estimation (In-Band Software Telemetry)

Because phone and receiver run on independent system clocks, software latency measurement requires high-precision clock offset calculation:

1. Receiver sends `ping` control message with receiver timestamp $T_{1\_rx}$.
2. Sender receives `ping` at $T_{2\_tx}$, adds sender timestamp $T_{3\_tx}$, and replies with `pong`.
3. Receiver records arrival timestamp $T_{4\_rx}$.

$$\text{RTT} = (T_{4\_rx} - T_{1\_rx}) - (T_{3\_tx} - T_{2\_tx})$$

$$\text{Clock Offset } \theta = \frac{(T_{2\_tx} - T_{1\_rx}) + (T_{3\_tx} - T_{4\_rx})}{2}$$

Adjusted transit time for frame $i$ captured at $T_{\text{cap\_i}}$ and received at $T_{\text{rx\_i}}$:

$$L_{\text{net\_est}} = (T_{\text{rx\_i}} - \theta) - T_{\text{cap\_i}}$$

### Technique B: Optical Millisecond Counter Verification (Ground Truth Calibration)

To validate software telemetry against true glass-to-glass latency:

1. Display a high-resolution millisecond timer on the receiver display.
2. Direct the phone camera towards the receiver screen, capturing the displayed timer.
3. Record both screens simultaneously using an external high-speed camera (240 FPS or 480 FPS slow-motion).
4. Measure the difference between the timer value shown on the receiver screen ($V_{\text{direct}}$) and the timer value rendered in the phone camera preview/softcam output ($V_{\text{camera}}$):

$$L_{g2g\_optical} = V_{\text{direct}} - V_{\text{camera}}$$

---

## 3. Network Impairment Suite

Network impairment testing evaluates protocol and receiver resilience under hostile Wi-Fi conditions using `phonecam-soak-sender.exe` and `scripts/run_network_impairment_matrix.py`.

### Impairment Parameters

| Impairment Parameter | Flag in Soak Sender | Range / Test Values | Description |
|---|---|---|---|
| **Uniform Loss** | `--inject-loss <pct>` | 0.0% – 5.0% | Simulates random UDP packet drop due to interference or weak signal. |
| **Jitter Delay** | `--jitter-ms <ms>` | 0.0 – 50.0 ms | Random packet transmission delay queued in a min-heap. |
| **Packet Reordering** | `--reorder-pct <pct>` | 0.0% – 5.0% | Holds packets out-of-order across adjacent frame boundaries. |
| **Burst Outage** | `--burst-loss <int,dur>` | e.g. `5000,200` | Complete packet drop window (e.g. 200 ms blackout every 5 seconds). |
| **Bandwidth Cap** | `--bw-cap-mbps <mbps>` | 10.0 – 40.0 Mbps | Token bucket rate-limiting simulating Wi-Fi link saturation. |

---

## 4. Telemetry Output & Automated Verification

Receiver telemetry is logged periodically (default: 1.0 second interval) and as a final JSON summary upon stream termination.

### Required JSON Metrics Schema
```json
{
  "duration_sec": 60.0,
  "packets_received": 215400,
  "packets_lost_raw": 4308,
  "nack_requests_sent": 4290,
  "packets_recovered_via_nack": 4280,
  "unrecovered_packet_loss": 28,
  "loss_percent": 0.013,
  "reordered_packets": 124,
  "frames_received": 3600,
  "frames_decoded": 3598,
  "frames_dropped": 2,
  "avg_decode_fps": 59.96,
  "latency_ms": {
    "p50": 24.5,
    "p95": 38.2,
    "p99": 47.8,
    "max": 54.1
  },
  "success": true
}
```

---

## 5. Verification Commands

Run the automated network impairment benchmark matrix:
```cmd
python scripts/run_network_impairment_matrix.py --duration 10
```

Run captured stream bitstream replay:
```cmd
python scripts/replay_captured_stream.py --fixture artifacts/zfold5-baseline/zfold5_canonical_au.hevc
```

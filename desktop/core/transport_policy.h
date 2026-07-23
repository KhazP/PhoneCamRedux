#pragma once

#include <string>

namespace phonecam {

enum class TransportPriority {
  PrimaryWiFi,
  SecondaryUsbFallback,
  LegacyRtspFallback
};

enum class MediaTransport {
  RtpUdp,
  MultiplexedTcp,
  LegacyRtsp
};

enum class PhysicalLink {
  WiFi,
  UsbAdb,
  Unknown
};

struct TransportPolicyDecision {
  PhysicalLink physicalLink = PhysicalLink::Unknown;
  MediaTransport mediaTransport = MediaTransport::RtpUdp;
  TransportPriority priority = TransportPriority::PrimaryWiFi;
  std::string fallbackReason;
  bool useTcp = false;
  std::string targetHost;
};

// Evaluates startup transport policy following the product hierarchy:
// 1. Wi-Fi (Primary) over RTP/UDP
// 2. USB (Secondary Fallback) over Multiplexed TCP
// 3. RTSP (Legacy Fallback)
TransportPolicyDecision evaluateTransportPolicy(
    bool autoUsbRequested,
    bool wiFiDiscovered,
    const std::string& wiFiIp,
    bool usbTunnelDetected,
    const std::string& usbIp,
    bool explicitTcp,
    bool explicitConnectGiven,
    const std::string& explicitHost,
    bool isRtspUrl);

std::string formatTransportReport(const TransportPolicyDecision& decision);

} // namespace phonecam

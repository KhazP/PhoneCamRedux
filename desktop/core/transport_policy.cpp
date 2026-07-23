#include "transport_policy.h"
#include <sstream>

namespace phonecam {

TransportPolicyDecision evaluateTransportPolicy(
    bool autoUsbRequested,
    bool wiFiDiscovered,
    const std::string& wiFiIp,
    bool usbTunnelDetected,
    const std::string& usbIp,
    bool explicitTcp,
    bool explicitConnectGiven,
    const std::string& explicitHost,
    bool isRtspUrl) {

  TransportPolicyDecision decision;

  if (isRtspUrl) {
    decision.physicalLink = PhysicalLink::WiFi;
    decision.mediaTransport = MediaTransport::LegacyRtsp;
    decision.priority = TransportPriority::LegacyRtspFallback;
    decision.useTcp = explicitTcp;
    decision.targetHost = explicitHost;
    decision.fallbackReason = "Explicit legacy RTSP URL specified";
    return decision;
  }

  // Case 4: Explicit --auto-usb takes immediate effect
  if (autoUsbRequested) {
    if (usbTunnelDetected || !usbIp.empty()) {
      decision.physicalLink = PhysicalLink::UsbAdb;
      decision.mediaTransport = MediaTransport::MultiplexedTcp;
      decision.priority = TransportPriority::SecondaryUsbFallback;
      decision.useTcp = true;
      decision.targetHost = usbIp.empty() ? "127.0.0.1" : usbIp;
      decision.fallbackReason = "Explicit --auto-usb requested";
      return decision;
    }
  }

  // Case 5: Explicit --connect PHONE_IP
  if (explicitConnectGiven && !explicitHost.empty()) {
    const bool isLoopback = (explicitHost == "127.0.0.1" || explicitHost == "localhost");
    if (isLoopback) {
      decision.physicalLink = PhysicalLink::UsbAdb;
      decision.mediaTransport = MediaTransport::MultiplexedTcp;
      decision.priority = TransportPriority::SecondaryUsbFallback;
      decision.useTcp = true;
      decision.targetHost = explicitHost;
      decision.fallbackReason = "Loopback target host specified";
    } else {
      decision.physicalLink = PhysicalLink::WiFi;
      decision.mediaTransport = explicitTcp ? MediaTransport::MultiplexedTcp : MediaTransport::RtpUdp;
      decision.priority = TransportPriority::PrimaryWiFi;
      decision.useTcp = explicitTcp;
      decision.targetHost = explicitHost;
    }
    return decision;
  }

  // Cases 1 & 2: Wi-Fi Discovery attempt first
  if (wiFiDiscovered && !wiFiIp.empty()) {
    decision.physicalLink = PhysicalLink::WiFi;
    decision.mediaTransport = explicitTcp ? MediaTransport::MultiplexedTcp : MediaTransport::RtpUdp;
    decision.priority = TransportPriority::PrimaryWiFi;
    decision.useTcp = explicitTcp;
    decision.targetHost = wiFiIp;
    return decision;
  }

  // Case 3: Wi-Fi unavailable, USB tunnel detected as secondary fallback
  if (usbTunnelDetected && !usbIp.empty()) {
    decision.physicalLink = PhysicalLink::UsbAdb;
    decision.mediaTransport = MediaTransport::MultiplexedTcp;
    decision.priority = TransportPriority::SecondaryUsbFallback;
    decision.useTcp = true;
    decision.targetHost = usbIp;
    decision.fallbackReason = "Wi-Fi discovery timed out; falling back to USB ADB tunnel";
    return decision;
  }

  // Unconnected default state
  decision.physicalLink = PhysicalLink::Unknown;
  decision.mediaTransport = MediaTransport::RtpUdp;
  decision.priority = TransportPriority::PrimaryWiFi;
  decision.fallbackReason = "No eligible Wi-Fi device or USB tunnel found";
  return decision;
}

std::string formatTransportReport(const TransportPolicyDecision& decision) {
  std::ostringstream ss;
  ss << "==================================================\n";
  ss << "Physical link:       ";
  switch (decision.physicalLink) {
    case PhysicalLink::WiFi: ss << "Wi-Fi\n"; break;
    case PhysicalLink::UsbAdb: ss << "USB/ADB\n"; break;
    default: ss << "Unknown\n"; break;
  }

  ss << "Media transport:     ";
  switch (decision.mediaTransport) {
    case MediaTransport::RtpUdp: ss << "RTP/UDP\n"; break;
    case MediaTransport::MultiplexedTcp: ss << "Multiplexed TCP\n"; break;
    case MediaTransport::LegacyRtsp: ss << "Legacy RTSP/RTP\n"; break;
  }

  ss << "Connection priority: ";
  switch (decision.priority) {
    case TransportPriority::PrimaryWiFi: ss << "Primary\n"; break;
    case TransportPriority::SecondaryUsbFallback: ss << "Fallback\n"; break;
    case TransportPriority::LegacyRtspFallback: ss << "Compatibility Fallback\n"; break;
  }

  if (!decision.fallbackReason.empty()) {
    ss << "Fallback reason:     " << decision.fallbackReason << "\n";
  }
  if (!decision.targetHost.empty()) {
    ss << "Target host:         " << decision.targetHost << "\n";
  }
  ss << "==================================================";
  return ss.str();
}

} // namespace phonecam

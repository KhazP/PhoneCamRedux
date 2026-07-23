#pragma once
#include <string>
#include <vector>
#include <map>
#include <chrono>
#include <mutex>
#include <memory>
#include <thread>
#include <atomic>
#include "control_parser.h"

namespace phonecam {

constexpr int kBeaconPort = 47823;
constexpr const char* kBeaconMulticastGroup = "239.255.47.82";

struct DiscoveredPhoneDevice {
    std::string deviceId;
    std::string deviceName;
    std::string platform; // "android" or "ios"
    std::string ip;
    int controlPort = 47822;
    int mediaPort = 5004;
    std::string rtspUrl;
    std::string pairCode;
    std::string state; // "idle", "streaming", "paired"
    int width = 3840;
    int height = 2160;
    int fps = 60;
    std::chrono::steady_clock::time_point lastSeen;
};

class BeaconListener {
public:
    BeaconListener();
    ~BeaconListener();

    bool start(int listenPort = kBeaconPort);
    void stop();

    // Retrieves list of active devices, purging any not seen for > 3.0s
    std::vector<DiscoveredPhoneDevice> getActiveDevices(const std::string& requiredPairCode = "");

    // Internal socket injection for testing / synthetic beacon verification
    void addSyntheticDevice(const DiscoveredPhoneDevice& dev);

private:
    void listenLoop();

    std::atomic<bool> running_{false};
    int listenPort_ = kBeaconPort;
    std::thread listenThread_;
    std::mutex devicesMutex_;
    std::map<std::string, DiscoveredPhoneDevice> devicesById_;
};

// Select a device from a discovered device list (interactive or automatic fallback)
DiscoveredPhoneDevice selectDeviceFromList(
    const std::vector<DiscoveredPhoneDevice>& devices,
    const std::string& requestedNameOrIp = "",
    bool autoSelectFirst = false
);

// Self-test for beacon discovery protocol
int runBeaconDiscoverySelfTest(const std::string& pairCode = "");

} // namespace phonecam

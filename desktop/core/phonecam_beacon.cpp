#include "phonecam_beacon.h"
#include <iostream>
#include <sstream>
#include <cstring>
#include <algorithm>
#include <iomanip>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#endif

namespace phonecam {

namespace {

#if defined(_WIN32)
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
inline void closeSocket(SocketHandle s) { closesocket(s); }
#else
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;
inline void closeSocket(SocketHandle s) { close(s); }
#endif

struct SocketRuntime {
    SocketRuntime() {
#if defined(_WIN32)
        WSADATA wsaData;
        WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif
    }
    ~SocketRuntime() {
#if defined(_WIN32)
        WSACleanup();
#endif
    }
};

} // namespace

BeaconListener::BeaconListener() {}

BeaconListener::~BeaconListener() {
    stop();
}

bool BeaconListener::start(int listenPort) {
    if (running_) return true;
    listenPort_ = listenPort;
    running_ = true;
    listenThread_ = std::thread(&BeaconListener::listenLoop, this);
    return true;
}

void BeaconListener::stop() {
    running_ = false;
    if (listenThread_.joinable()) {
        listenThread_.join();
    }
}

void BeaconListener::addSyntheticDevice(const DiscoveredPhoneDevice& dev) {
    std::lock_guard<std::mutex> lock(devicesMutex_);
    DiscoveredPhoneDevice d = dev;
    d.lastSeen = std::chrono::steady_clock::now();
    devicesById_[d.deviceId] = d;
}

void BeaconListener::listenLoop() {
    SocketRuntime runtime;

    SocketHandle sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == kInvalidSocket) {
        return;
    }

    int reuse = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));

#if defined(SO_REUSEPORT)
    setsockopt(sock, SOL_SOCKET, SO_REUSEPORT, (const char*)&reuse, sizeof(reuse));
#endif

    sockaddr_in bindAddr{};
    bindAddr.sin_family = AF_INET;
    bindAddr.sin_port = htons(static_cast<uint16_t>(listenPort_));
    bindAddr.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(sock, (sockaddr*)&bindAddr, sizeof(bindAddr)) < 0) {
        closeSocket(sock);
        return;
    }

    // Join IPv4 Multicast Group 239.255.47.82
    ip_mreq mreq{};
    inet_pton(AF_INET, kBeaconMulticastGroup, &mreq.imr_multiaddr);
    mreq.imr_interface.s_addr = htonl(INADDR_ANY);
    setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char*)&mreq, sizeof(mreq));

    // Set receive timeout to 500ms so loop can check running_ flag
#if defined(_WIN32)
    DWORD tv = 500;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv));
#else
    struct timeval tv{};
    tv.tv_sec = 0;
    tv.tv_usec = 500000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv));
#endif

    std::vector<char> buffer(4096);

    while (running_) {
        sockaddr_in srcAddr{};
        socklen_t srcLen = sizeof(srcAddr);

        int recvd = recvfrom(sock, buffer.data(), static_cast<int>(buffer.size() - 1), 0,
                             (sockaddr*)&srcAddr, &srcLen);

        if (recvd > 0) {
            buffer[recvd] = '\0';
            std::string payload(buffer.data(), recvd);

            char ipBuf[INET_ADDRSTRLEN]{};
            inet_ntop(AF_INET, &srcAddr.sin_addr, ipBuf, sizeof(ipBuf));
            std::string senderIp(ipBuf);

            JsonValue root = JsonParser::parse(payload);
            if (root.isObject() && root["magic"].strVal == "PHONECAM_BEACON") {
                DiscoveredPhoneDevice dev;
                dev.deviceId = root["device_id"].strVal.empty() ? senderIp : root["device_id"].strVal;
                dev.deviceName = root["device_name"].strVal.empty() ? "PhoneCam Device" : root["device_name"].strVal;
                dev.platform = root["platform"].strVal.empty() ? "android" : root["platform"].strVal;
                dev.ip = root["ip"].strVal.empty() ? senderIp : root["ip"].strVal;
                dev.controlPort = root["control_port"].isNumber() ? static_cast<int>(root["control_port"].numVal) : 47822;
                dev.mediaPort = root["media_port"].isNumber() ? static_cast<int>(root["media_port"].numVal) : 5004;
                dev.rtspUrl = root["rtsp_url"].strVal;
                dev.pairCode = root["pair_code"].strVal;
                dev.state = root["state"].strVal.empty() ? "idle" : root["state"].strVal;

                const auto& res = root["active_resolution"];
                if (res.isObject()) {
                    dev.width = res["width"].isNumber() ? static_cast<int>(res["width"].numVal) : 3840;
                    dev.height = res["height"].isNumber() ? static_cast<int>(res["height"].numVal) : 2160;
                    dev.fps = res["fps"].isNumber() ? static_cast<int>(res["fps"].numVal) : 60;
                }

                dev.lastSeen = std::chrono::steady_clock::now();

                std::lock_guard<std::mutex> lock(devicesMutex_);
                devicesById_[dev.deviceId] = dev;
            }
        }
    }

    closeSocket(sock);
}

std::vector<DiscoveredPhoneDevice> BeaconListener::getActiveDevices(const std::string& requiredPairCode) {
    std::lock_guard<std::mutex> lock(devicesMutex_);
    auto now = std::chrono::steady_clock::now();
    std::vector<DiscoveredPhoneDevice> active;

    for (auto it = devicesById_.begin(); it != devicesById_.end(); ) {
        double elapsedSec = std::chrono::duration<double>(now - it->second.lastSeen).count();
        if (elapsedSec > 3.0) {
            it = devicesById_.erase(it);
        } else {
            if (requiredPairCode.empty() || it->second.pairCode == requiredPairCode) {
                active.push_back(it->second);
            }
            ++it;
        }
    }
    return active;
}

DiscoveredPhoneDevice selectDeviceFromList(
    const std::vector<DiscoveredPhoneDevice>& devices,
    const std::string& requestedNameOrIp,
    bool autoSelectFirst
) {
    if (devices.empty()) {
        throw std::runtime_error("No PhoneCam beacon devices found.");
    }
    if (!requestedNameOrIp.empty()) {
        for (const auto& dev : devices) {
            if (dev.deviceName.find(requestedNameOrIp) != std::string::npos || dev.ip == requestedNameOrIp || dev.deviceId == requestedNameOrIp) {
                return dev;
            }
        }
        std::cerr << "Requested device '" << requestedNameOrIp << "' not found in beacon list. Falling back to pick-list.\n";
    }

    if (devices.size() == 1 || autoSelectFirst) {
        return devices.front();
    }

    std::cout << "\nDiscovered " << devices.size() << " PhoneCam Sender(s):\n";
    std::cout << " --------------------------------------------------------------------------------------\n";
    std::cout << " # | Device Name        | IP Address   | Platform | State     | Resolution | Pair Code\n";
    std::cout << " --------------------------------------------------------------------------------------\n";

    for (size_t i = 0; i < devices.size(); ++i) {
        const auto& d = devices[i];
        std::cout << " " << std::setw(2) << (i + 1) << " | "
                  << std::setw(18) << (d.deviceName.substr(0, 18)) << " | "
                  << std::setw(12) << d.ip << " | "
                  << std::setw(8) << d.platform << " | "
                  << std::setw(9) << d.state << " | "
                  << d.width << "x" << d.height << "@" << d.fps << " | "
                  << d.pairCode << "\n";
    }
    std::cout << " --------------------------------------------------------------------------------------\n";
    std::cout << "Select device number [1-" << devices.size() << "] or press Enter for default [1]: ";

    std::string input;
    std::getline(std::cin, input);
    int choice = 1;
    try {
        if (!input.empty()) choice = std::stoi(input);
    } catch (...) { choice = 1; }

    choice = std::clamp(choice, 1, static_cast<int>(devices.size()));
    return devices[choice - 1];
}

int runBeaconDiscoverySelfTest(const std::string& pairCode) {
    BeaconListener listener;
    if (!listener.start()) {
        std::cerr << "Failed to start BeaconListener for self-test.\n";
        return 2;
    }

    // Inject a synthetic device
    DiscoveredPhoneDevice dev;
    dev.deviceId = "test-device-123";
    dev.deviceName = "Synthetic PhoneCam";
    dev.platform = "android";
    dev.ip = "127.0.0.1";
    dev.controlPort = 47822;
    dev.mediaPort = 5004;
    dev.pairCode = pairCode.empty() ? "123456" : pairCode;
    dev.state = "idle";
    dev.width = 3840;
    dev.height = 2160;
    dev.fps = 60;

    listener.addSyntheticDevice(dev);

    auto active = listener.getActiveDevices(dev.pairCode);
    listener.stop();

    if (active.empty()) {
        std::cerr << "Beacon self-test failed: device not returned from getActiveDevices.\n";
        return 2;
    }

    if (active.front().deviceId != dev.deviceId || active.front().deviceName != dev.deviceName) {
        std::cerr << "Beacon self-test failed: device properties mismatch.\n";
        return 2;
    }

    std::cout << "Beacon discovery self-test PASSED.\n";
    return 0;
}

} // namespace phonecam

#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "rtp_hevc.h"
#include "playout_buffer.h"
#include "latency_controller.h"
#include <string>
#include <vector>
#include <atomic>
#include <thread>
#include <mutex>
#include <functional>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
#define INVALID_SOCKET_VAL INVALID_SOCKET
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
using socket_t = int;
#define INVALID_SOCKET_VAL -1
#endif

#include "control_parser.h"
#include <algorithm>

namespace phonecam {

enum class TransportMode {
    UDP,
    TCP
};

enum class ClientState {
    Disconnected,
    Connecting,
    Handshaking,
    Streaming,
    Reconnecting
};

class LatencyTracker {
public:
    explicit LatencyTracker(size_t capacity = 1000) : capacity_(capacity) {}

    void addSample(double latencyMs) {
        std::lock_guard<std::mutex> lock(mutex_);
        samples_.push_back(latencyMs);
        if (samples_.size() > capacity_) {
            samples_.erase(samples_.begin());
        }
    }

    void getPercentiles(double& p50, double& p95) const {
        std::lock_guard<std::mutex> lock(mutex_);
        if (samples_.empty()) {
            p50 = 0.0;
            p95 = 0.0;
            return;
        }
        std::vector<double> sorted = samples_;
        std::sort(sorted.begin(), sorted.end());
        size_t idx50 = static_cast<size_t>(0.50 * (sorted.size() - 1));
        size_t idx95 = static_cast<size_t>(0.95 * (sorted.size() - 1));
        p50 = sorted[idx50];
        p95 = sorted[idx95];
    }

private:
    size_t capacity_;
    mutable std::mutex mutex_;
    std::vector<double> samples_;
};

struct BitrateTier {
    int tierIndex;
    std::string profileName;
    int width;
    int height;
    int fps;
    int targetBitrate;
    int floorBitrate;
    int ceilingBitrate;
};

class AbrController {
public:
    AbrController();

    struct Action {
        bool tierChanged = false;
        bool bitrateChanged = false;
        bool needPli = false;
        int newTierIndex = 0;
        int newBitrate = 0;
        std::string reason;
    };

    Action processFeedback(const ControlMessage& feedback);

    int currentTierIndex() const { return currentTier_; }
    int currentBitrate() const { return currentBitrate_; }
    std::string congestionState() const { return congestionState_; }

    const BitrateTier& currentTier() const;

private:
    int currentTier_ = 0;
    int currentBitrate_ = 35000000;
    std::string congestionState_ = "normal";

    int consecutiveOveruse_ = 0;
    int consecutiveModerateLoss_ = 0;
    int consecutiveGood_ = 0;
    int consecutiveCeilingGood_ = 0;
    int consecutiveElevatedRtt_ = 0;
};

class PhoneCamClient {
public:
    PhoneCamClient(TransportMode mode, const std::string& host, int controlPort = 47822, int mediaPort = 5004);
    ~PhoneCamClient();

    bool start(int targetWidth = 1280, int targetHeight = 720, int targetFps = 30, socket_t connectedSocket = INVALID_SOCKET_VAL);
    void stop();
    void setPlayoutDelayMs(int milliseconds) { manualDelayMs_ = milliseconds; playoutBuffer_.setTargetDelay(milliseconds); }
    bool isRunning() const { return running_.load(); }
    void requestKeyFrame() { sendJson(makePliMessage()); }
    ClientState getState() const { return state_.load(); }

    using FrameCallback = std::function<void(const uint8_t* data, size_t len, uint32_t timestamp, bool complete)>;
    void setFrameCallback(FrameCallback cb) { frameCallback_ = cb; }

    struct ClientStats {
        uint64_t networkPackets = 0;
        uint64_t networkBytes = 0;
        double lossPercent = 0.0;
        uint64_t nackRecoveries = 0;
        double jitterMs = 0.0;
        int playoutDelayMs = 0;
        double networkFps = 0.0;
        double decodeFps = 0.0;
        double avgFrameAgeMs = 0.0;
        double p50LatencyMs = 0.0;
        double p95LatencyMs = 0.0;
        int currentTierIndex = 0;
        int currentBitrate = 0;
        std::string congestionState = "normal";
    };
    ClientStats getStats();
    struct NegotiatedFormat { int width = 0, height = 0, fps = 0; };
    NegotiatedFormat negotiatedFormat();

    void reportDecodedFrame(uint32_t rtpTimestamp);
    void recordLatencySample(double latencyMs);

    void setDiagnosticOptions(const std::string& diagnosticDir, bool dumpRtp, bool dumpAccessUnits);
    double getMeasuredRttMs() const { return currentRttMs_.load(); }

    AbrController& getAbrController() { return abrController_; }

private:
    void controlThreadFunc();
    void mediaThreadFunc();
    void keepaliveThreadFunc();
    void playoutThreadFunc();

    bool receiveExact(uint8_t* data, size_t size);
    void sendJson(const std::string& json);
    void sendBinary(const std::vector<uint8_t>& data);
    void handleControlMessage(const std::string& json);
    void handleFeedbackPacket(const ControlMessage& msg);

    void dumpRtpPacket(const uint8_t* data, size_t len);
    void dumpAccessUnit(const uint8_t* data, size_t len);

    void transitionTo(ClientState newState);
    bool performReconnection();
    void updateLastPacketTime();

    TransportMode mode_;
    std::string host_;
    int controlPort_;
    int mediaPort_;

    std::atomic<ClientState> state_{ClientState::Disconnected};
    std::atomic<bool> running_{false};
    std::atomic<bool> isReconnecting_{false};
    std::atomic<int64_t> lastPacketReceivedMs_{0};
    std::mutex reconnectMutex_;
    std::mutex sendMutex_;
    bool winsockStarted_ = false;
    bool awaitingKeyFrame_ = true;
    std::atomic<int> manualDelayMs_{-1};
    LatencyController latency_;
    std::atomic<int> adaptiveDelayMs_{10};
    socket_t controlSocket_;
    socket_t mediaSocket_;

    std::thread controlThread_;
    std::thread mediaThread_;
    std::thread keepaliveThread_;
    std::thread playoutThread_;

    RtpHevcDepacketizer depacketizer_;
    PlayoutBuffer playoutBuffer_;
    FrameCallback frameCallback_;

    sockaddr_in controlServerAddr_{};
    std::chrono::steady_clock::time_point lastPliTime_{};

    // Stats
    std::mutex statsMutex_;
    NegotiatedFormat negotiatedFormat_;
    uint64_t totalPacketsReceived_ = 0;
    uint64_t totalBytesReceived_ = 0;
    uint64_t packetsLost_ = 0;
    uint64_t nackRecoveries_ = 0;
    double currentJitterMs_ = 0.0;
    std::atomic<double> currentRttMs_{0.0};

    uint64_t framesReceivedInInterval_ = 0;
    uint64_t framesDecoded_ = 0;
    double lastNetworkFps_ = 0.0;
    double lastDecodeFps_ = 0.0;
    double runningFrameAgeMsSum_ = 0.0;
    uint64_t frameAgeCount_ = 0;

    std::chrono::steady_clock::time_point lastStatsTime_;

    bool hasFirstTimestamp_ = false;
    uint32_t firstRtpTimestamp_ = 0;
    uint32_t lastRtpTimestamp_ = 0;
    int64_t elapsedRtpTicks_ = 0;
    std::chrono::steady_clock::time_point firstFrameTime_;

    int targetWidth_ = 1280;
    int targetHeight_ = 720;
    int targetFps_ = 30;

    LatencyTracker latencyTracker_;
    AbrController abrController_;
    uint32_t feedbackSeq_ = 0;

    std::string diagnosticDir_;
    bool dumpRtp_ = false;
    bool dumpAccessUnits_ = false;
    std::mutex dumpMutex_;
    std::vector<uint8_t> rtpDumpBuffer_;
    std::vector<uint8_t> auDumpBuffer_;
};

} // namespace phonecam

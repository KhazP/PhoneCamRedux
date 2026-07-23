#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "phonecam_client.h"
#include "control_parser.h"
#include <iostream>
#include <fstream>
#include <sstream>
#include <cstring>
#include <chrono>
#include <algorithm>

#ifdef max
#undef max
#endif
#ifdef min
#undef min
#endif

namespace phonecam {

#if defined(_WIN32)
static void close_sock(socket_t s) { ::closesocket(s); }
#else
static void close_sock(socket_t s) { ::close(s); }
#endif

static const BitrateTier kTiers[4] = {
    {0, "4K60 HEVC", 3840, 2160, 60, 35000000, 25000000, 40000000},
    {1, "4K30 HEVC", 3840, 2160, 30, 20000000, 15000000, 25000000},
    {2, "1080p60 HEVC", 1920, 1080, 60, 12000000, 8000000, 15000000},
    {3, "1080p30 HEVC", 1920, 1080, 30, 6000000, 4000000, 8000000}
};

AbrController::AbrController() : currentTier_(0), currentBitrate_(35000000), congestionState_("normal") {}

const BitrateTier& AbrController::currentTier() const {
    return kTiers[currentTier_];
}

AbrController::Action AbrController::processFeedback(const ControlMessage& feedback) {
    Action action;
    action.newTierIndex = currentTier_;
    action.newBitrate = currentBitrate_;

    // Delay overuse detection
    if (feedback.arrivalDeltaMs > 15.0 || feedback.congestionState == "overuse") {
        congestionState_ = "overuse";
        consecutiveOveruse_++;
    } else if (feedback.arrivalDeltaMs < -15.0 || feedback.congestionState == "underuse") {
        congestionState_ = "underuse";
        consecutiveOveruse_ = 0;
    } else {
        congestionState_ = "normal";
        consecutiveOveruse_ = 0;
    }

    // Rule 1: Emergency Step-Down (Outage Guard)
    if (feedback.lossFraction > 0.05 || feedback.nackRate > 50.0) {
        int targetBitrate = static_cast<int>(currentBitrate_ * 0.75);
        if (targetBitrate < currentTier().floorBitrate && currentTier_ < 3) {
            currentTier_++;
            currentBitrate_ = currentTier().targetBitrate;
            action.tierChanged = true;
            action.needPli = true;
            action.reason = "Emergency step-down (loss > 5% or NACK rate > 50)";
        } else {
            currentBitrate_ = std::max(targetBitrate, currentTier().floorBitrate);
            action.bitrateChanged = true;
            action.reason = "Emergency bitrate reduction";
        }
        consecutiveGood_ = 0;
        consecutiveCeilingGood_ = 0;
        action.newTierIndex = currentTier_;
        action.newBitrate = currentBitrate_;
        return action;
    }

    // Rule 2: In-Tier Throttling
    if (feedback.lossFraction > 0.02) {
        consecutiveModerateLoss_++;
        if (consecutiveModerateLoss_ >= 2) {
            int targetBitrate = static_cast<int>(currentBitrate_ * 0.90);
            if (targetBitrate < currentTier().floorBitrate && currentTier_ < 3) {
                currentTier_++;
                currentBitrate_ = currentTier().targetBitrate;
                action.tierChanged = true;
                action.needPli = true;
                action.reason = "Moderate loss step-down";
            } else {
                currentBitrate_ = std::max(targetBitrate, currentTier().floorBitrate);
                action.bitrateChanged = true;
                action.reason = "Moderate loss bitrate reduction";
            }
            consecutiveModerateLoss_ = 0;
            consecutiveGood_ = 0;
            consecutiveCeilingGood_ = 0;
            action.newTierIndex = currentTier_;
            action.newBitrate = currentBitrate_;
            return action;
        }
    } else {
        consecutiveModerateLoss_ = 0;
    }

    // Rule 3: Delay-based Queue Draining (GCC Overuse Signal)
    if (consecutiveOveruse_ >= 3) {
        int targetBitrate = static_cast<int>(currentBitrate_ * 0.85);
        if (targetBitrate < currentTier().floorBitrate && currentTier_ < 3) {
            currentTier_++;
            currentBitrate_ = currentTier().targetBitrate;
            action.tierChanged = true;
            action.reason = "Delay overuse step-down";
        } else {
            currentBitrate_ = std::max(targetBitrate, currentTier().floorBitrate);
            action.bitrateChanged = true;
            action.reason = "Delay overuse bitrate reduction";
        }
        consecutiveOveruse_ = 0;
        consecutiveGood_ = 0;
        consecutiveCeilingGood_ = 0;
        action.newTierIndex = currentTier_;
        action.newBitrate = currentBitrate_;
        return action;
    }

    // Rule 4: High RTT / Jitter
    if (feedback.rttMs > 150.0 || feedback.jitterMs > 30.0) {
        consecutiveElevatedRtt_++;
        if (consecutiveElevatedRtt_ >= 8) {
            currentBitrate_ = std::min(currentBitrate_, currentTier().floorBitrate);
            if (currentTier_ < 3) {
                currentTier_++;
                currentBitrate_ = currentTier().targetBitrate;
                action.tierChanged = true;
                action.reason = "High RTT / jitter step-down";
            } else {
                action.bitrateChanged = true;
                action.reason = "High RTT / jitter bitrate floor cap";
            }
            consecutiveElevatedRtt_ = 0;
            consecutiveGood_ = 0;
            consecutiveCeilingGood_ = 0;
            action.newTierIndex = currentTier_;
            action.newBitrate = currentBitrate_;
            return action;
        }
    } else {
        consecutiveElevatedRtt_ = 0;
    }

    // Step-Up Logic (Probing & Recovery)
    bool goodCondition = (feedback.lossFraction < 0.005) &&
                         (feedback.jitterMs < 10.0) &&
                         (feedback.rttMs < 50.0 || feedback.rttMs == 0.0) &&
                         (feedback.arrivalDeltaMs <= 2.0) &&
                         (congestionState_ != "overuse");

    if (goodCondition) {
        consecutiveGood_++;
        if (currentBitrate_ >= currentTier().ceilingBitrate) {
            consecutiveCeilingGood_++;
        } else {
            consecutiveCeilingGood_ = 0;
        }

        if (consecutiveCeilingGood_ >= 20) {
            if (currentTier_ > 0) {
                currentTier_--;
                currentBitrate_ = currentTier().floorBitrate;
                action.tierChanged = true;
                action.reason = "Sustained stability step-up tier";
            }
            consecutiveCeilingGood_ = 0;
            consecutiveGood_ = 0;
        } else if (consecutiveGood_ >= 10) {
            int newBitrate = static_cast<int>(currentBitrate_ * 1.05);
            newBitrate = std::min(newBitrate, currentTier().ceilingBitrate);
            if (newBitrate != currentBitrate_) {
                currentBitrate_ = newBitrate;
                action.bitrateChanged = true;
                action.reason = "Sustained stability bitrate ramp-up";
            }
            consecutiveGood_ = 0;
        }
    } else {
        consecutiveGood_ = 0;
        consecutiveCeilingGood_ = 0;
    }

    action.newTierIndex = currentTier_;
    action.newBitrate = currentBitrate_;
    return action;
}

void PhoneCamClient::transitionTo(ClientState newState) {
    state_.store(newState);
}

void PhoneCamClient::updateLastPacketTime() {
    lastPacketReceivedTime_ = std::chrono::steady_clock::now();
}

void PhoneCamClient::setDiagnosticOptions(const std::string& diagnosticDir, bool dumpRtp, bool dumpAccessUnits) {
    diagnosticDir_ = diagnosticDir;
    dumpRtp_ = dumpRtp;
    dumpAccessUnits_ = dumpAccessUnits;
}

void PhoneCamClient::dumpRtpPacket(const uint8_t* data, size_t len) {
    if (!dumpRtp_ || !data || len == 0) return;
    std::lock_guard<std::mutex> lock(dumpMutex_);
    std::string path = diagnosticDir_.empty() ? "rtp_dump.bin" : (diagnosticDir_ + "/rtp_dump.bin");
    std::ofstream out(path, std::ios::binary | std::ios::app);
    if (out) {
        uint32_t len32 = static_cast<uint32_t>(len);
        out.write(reinterpret_cast<const char*>(&len32), sizeof(len32));
        out.write(reinterpret_cast<const char*>(data), len);
    }
}

void PhoneCamClient::dumpAccessUnit(const uint8_t* data, size_t len) {
    if (!dumpAccessUnits_ || !data || len == 0) return;
    std::lock_guard<std::mutex> lock(dumpMutex_);
    std::string path = diagnosticDir_.empty() ? "access_units.hevc" : (diagnosticDir_ + "/access_units.hevc");
    std::ofstream out(path, std::ios::binary | std::ios::app);
    if (out) {
        out.write(reinterpret_cast<const char*>(data), len);
    }
}

PhoneCamClient::PhoneCamClient(TransportMode mode, const std::string& host, int controlPort, int mediaPort)
    : mode_(mode), host_(host), controlPort_(controlPort), mediaPort_(mediaPort),
      controlSocket_(INVALID_SOCKET_VAL), mediaSocket_(INVALID_SOCKET_VAL),
      playoutBuffer_(mode == TransportMode::TCP ? 0 : 50) {
    
    state_.store(ClientState::Disconnected);
    lastPacketReceivedTime_ = std::chrono::steady_clock::now();

    depacketizer_.setAccessUnitCallback([this](const uint8_t* data, size_t len, uint32_t timestamp, bool complete, uint32_t captureTimestampUs) {
        updateLastPacketTime();
        if (dumpAccessUnits_) {
            dumpAccessUnit(data, len);
        }
        playoutBuffer_.push(std::vector<uint8_t>(data, data + len), timestamp, complete, captureTimestampUs);
        if (!complete && mode_ == TransportMode::UDP) {
            sendJson(makePliMessage());
        }
    });

    depacketizer_.setNackCallback([this](const std::vector<uint16_t>& seqs) {
        if (mode_ == TransportMode::UDP) {
            sendJson(makeNackMessage(seqs));
        }
    });

    lastStatsTime_ = std::chrono::steady_clock::now();
}

PhoneCamClient::~PhoneCamClient() {
    stop();
}

bool PhoneCamClient::start(int targetWidth, int targetHeight, int targetFps) {
    targetWidth_ = targetWidth;
    targetHeight_ = targetHeight;
    targetFps_ = targetFps;
    running_ = true;
    transitionTo(ClientState::Connecting);
    updateLastPacketTime();

#if defined(_WIN32)
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif

    if (mode_ == TransportMode::UDP) {
        controlSocket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (controlSocket_ == INVALID_SOCKET_VAL) {
            transitionTo(ClientState::Disconnected);
            return false;
        }

        int reuse = 1;
        setsockopt(controlSocket_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

#if defined(_WIN32)
        DWORD tvMs = 500;
        setsockopt(controlSocket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tvMs), sizeof(tvMs));
#else
        struct timeval tv; tv.tv_sec = 0; tv.tv_usec = 500000;
        setsockopt(controlSocket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
#endif

        sockaddr_in localCtrl{};
        localCtrl.sin_family = AF_INET;
        localCtrl.sin_addr.s_addr = htonl(INADDR_ANY);
        localCtrl.sin_port = htons(0);
        if (bind(controlSocket_, reinterpret_cast<sockaddr*>(&localCtrl), sizeof(localCtrl)) < 0) {
            transitionTo(ClientState::Disconnected);
            return false;
        }

        controlServerAddr_.sin_family = AF_INET;
        controlServerAddr_.sin_port = htons(controlPort_);
        inet_pton(AF_INET, host_.c_str(), &controlServerAddr_.sin_addr);

        mediaSocket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (mediaSocket_ == INVALID_SOCKET_VAL) {
            transitionTo(ClientState::Disconnected);
            return false;
        }

        setsockopt(mediaSocket_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
        int rcvBuf = 8 * 1024 * 1024;
        setsockopt(mediaSocket_, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvBuf), sizeof(rcvBuf));

#if defined(_WIN32)
        setsockopt(mediaSocket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tvMs), sizeof(tvMs));
#else
        setsockopt(mediaSocket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
#endif

        sockaddr_in localMedia{};
        localMedia.sin_family = AF_INET;
        localMedia.sin_addr.s_addr = htonl(INADDR_ANY);
        localMedia.sin_port = htons(mediaPort_);
        if (bind(mediaSocket_, reinterpret_cast<sockaddr*>(&localMedia), sizeof(localMedia)) < 0) {
            transitionTo(ClientState::Disconnected);
            return false;
        }

        controlThread_ = std::thread(&PhoneCamClient::controlThreadFunc, this);
        mediaThread_ = std::thread(&PhoneCamClient::mediaThreadFunc, this);
        transitionTo(ClientState::Handshaking);
        sendJson(makeConnectMessage(targetWidth_, targetHeight_, targetFps_, "udp", mediaPort_));
    } else {
        controlSocket_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (controlSocket_ == INVALID_SOCKET_VAL) {
            transitionTo(ClientState::Disconnected);
            return false;
        }

        int reuse = 1;
        setsockopt(controlSocket_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

#if defined(_WIN32)
        DWORD tvMs = 500;
        setsockopt(controlSocket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tvMs), sizeof(tvMs));
#else
        struct timeval tv; tv.tv_sec = 0; tv.tv_usec = 500000;
        setsockopt(controlSocket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
#endif

        sockaddr_in serverAddr{};
        serverAddr.sin_family = AF_INET;
        serverAddr.sin_port = htons(controlPort_);
        inet_pton(AF_INET, host_.c_str(), &serverAddr.sin_addr);

        if (connect(controlSocket_, reinterpret_cast<sockaddr*>(&serverAddr), sizeof(serverAddr)) < 0) {
            transitionTo(ClientState::Disconnected);
            return false;
        }

        controlThread_ = std::thread(&PhoneCamClient::controlThreadFunc, this);
        transitionTo(ClientState::Handshaking);
        sendJson(makeConnectMessage(targetWidth_, targetHeight_, targetFps_, "tcp", 0));
    }

    keepaliveThread_ = std::thread(&PhoneCamClient::keepaliveThreadFunc, this);
    playoutThread_ = std::thread(&PhoneCamClient::playoutThreadFunc, this);
    return true;
}

void PhoneCamClient::stop() {
    if (!running_) return;
    sendJson(makeStopMessage());
    running_ = false;
    transitionTo(ClientState::Disconnected);

    if (controlSocket_ != INVALID_SOCKET_VAL) {
        close_sock(controlSocket_);
        controlSocket_ = INVALID_SOCKET_VAL;
    }
    if (mediaSocket_ != INVALID_SOCKET_VAL) {
        close_sock(mediaSocket_);
        mediaSocket_ = INVALID_SOCKET_VAL;
    }

    auto selfId = std::this_thread::get_id();
    if (controlThread_.joinable() && controlThread_.get_id() != selfId) controlThread_.join();
    if (mediaThread_.joinable() && mediaThread_.get_id() != selfId) mediaThread_.join();
    if (keepaliveThread_.joinable() && keepaliveThread_.get_id() != selfId) keepaliveThread_.join();
    if (playoutThread_.joinable() && playoutThread_.get_id() != selfId) playoutThread_.join();

#if defined(_WIN32)
    WSACleanup();
#endif
}

bool PhoneCamClient::performReconnection() {
    bool expected = false;
    if (!isReconnecting_.compare_exchange_strong(expected, true)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(reconnectMutex_);
    transitionTo(ClientState::Reconnecting);

    auto startRecovery = std::chrono::steady_clock::now();
    bool reconnected = false;

    while (running_ && !reconnected) {
        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - startRecovery).count() > 3000) {
            break;
        }

        if (controlSocket_ != INVALID_SOCKET_VAL) {
            close_sock(controlSocket_);
            controlSocket_ = INVALID_SOCKET_VAL;
        }
        if (mediaSocket_ != INVALID_SOCKET_VAL) {
            close_sock(mediaSocket_);
            mediaSocket_ = INVALID_SOCKET_VAL;
        }

        if (mode_ == TransportMode::UDP) {
            controlSocket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            mediaSocket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (controlSocket_ != INVALID_SOCKET_VAL && mediaSocket_ != INVALID_SOCKET_VAL) {
                int reuse = 1;
                setsockopt(controlSocket_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
                setsockopt(mediaSocket_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

#if defined(_WIN32)
                DWORD tvMs = 500;
                setsockopt(controlSocket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tvMs), sizeof(tvMs));
                setsockopt(mediaSocket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tvMs), sizeof(tvMs));
#else
                struct timeval tv; tv.tv_sec = 0; tv.tv_usec = 500000;
                setsockopt(controlSocket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
                setsockopt(mediaSocket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
#endif

                sockaddr_in localCtrl{};
                localCtrl.sin_family = AF_INET;
                localCtrl.sin_addr.s_addr = htonl(INADDR_ANY);
                localCtrl.sin_port = htons(0);

                sockaddr_in localMedia{};
                localMedia.sin_family = AF_INET;
                localMedia.sin_addr.s_addr = htonl(INADDR_ANY);
                localMedia.sin_port = htons(mediaPort_);

                if (bind(controlSocket_, reinterpret_cast<sockaddr*>(&localCtrl), sizeof(localCtrl)) == 0 &&
                    bind(mediaSocket_, reinterpret_cast<sockaddr*>(&localMedia), sizeof(localMedia)) == 0) {

                    sendJson(makeConnectMessage(targetWidth_, targetHeight_, targetFps_, "udp", mediaPort_));
                    sendJson(makeStartMessage());
                    sendJson(makePliMessage());

                    updateLastPacketTime();
                    reconnected = true;
                    transitionTo(ClientState::Streaming);
                    break;
                }
            }
        } else {
            controlSocket_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (controlSocket_ != INVALID_SOCKET_VAL) {
                int reuse = 1;
                setsockopt(controlSocket_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

#if defined(_WIN32)
                DWORD tvMs = 500;
                setsockopt(controlSocket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tvMs), sizeof(tvMs));
#else
                struct timeval tv; tv.tv_sec = 0; tv.tv_usec = 500000;
                setsockopt(controlSocket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
#endif

                sockaddr_in serverAddr{};
                serverAddr.sin_family = AF_INET;
                serverAddr.sin_port = htons(controlPort_);
                inet_pton(AF_INET, host_.c_str(), &serverAddr.sin_addr);

                if (connect(controlSocket_, reinterpret_cast<sockaddr*>(&serverAddr), sizeof(serverAddr)) == 0) {
                    sendJson(makeConnectMessage(targetWidth_, targetHeight_, targetFps_, "tcp", 0));
                    sendJson(makeStartMessage());
                    sendJson(makePliMessage());

                    updateLastPacketTime();
                    reconnected = true;
                    transitionTo(ClientState::Streaming);
                    break;
                }
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    if (!reconnected) {
        transitionTo(ClientState::Disconnected);
        running_ = false;
    }

    isReconnecting_.store(false);
    return reconnected;
}

void PhoneCamClient::sendJson(const std::string& json) {
    if (controlSocket_ == INVALID_SOCKET_VAL) return;

    if (mode_ == TransportMode::UDP) {
        sendto(controlSocket_, json.data(), static_cast<int>(json.size()), 0,
               reinterpret_cast<sockaddr*>(&controlServerAddr_), sizeof(controlServerAddr_));
    } else {
        uint8_t header[6];
        header[0] = 0x01;
        header[1] = 0x00;
        uint32_t len = static_cast<uint32_t>(json.size());
        header[2] = (len >> 24) & 0xFF;
        header[3] = (len >> 16) & 0xFF;
        header[4] = (len >> 8) & 0xFF;
        header[5] = len & 0xFF;

        send(controlSocket_, reinterpret_cast<const char*>(header), 6, 0);
        send(controlSocket_, json.data(), static_cast<int>(json.size()), 0);
    }
}

void PhoneCamClient::sendBinary(const std::vector<uint8_t>& data) {
    if (controlSocket_ == INVALID_SOCKET_VAL || data.empty()) return;
    if (mode_ == TransportMode::UDP) {
        sendto(controlSocket_, reinterpret_cast<const char*>(data.data()), static_cast<int>(data.size()), 0,
               reinterpret_cast<sockaddr*>(&controlServerAddr_), sizeof(controlServerAddr_));
    }
}

void PhoneCamClient::handleControlMessage(const std::string& json) {
    updateLastPacketTime();
    ControlMessage msg = parseControlMessage(json);
    if (msg.type == "connect_ack") {
        if (msg.status == "success") {
            sendJson(makeStartMessage());
            transitionTo(ClientState::Streaming);
        }
    } else if (msg.type == "ping") {
        sendJson(makePongMessage(msg.timestamp));
    } else if (msg.type == "pong") {
        uint64_t nowMs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        if (msg.timestamp > 0 && nowMs >= msg.timestamp) {
            double rtt = static_cast<double>(nowMs - msg.timestamp);
            currentRttMs_.store(rtt);
        }
    } else if (msg.type == "feedback") {
        handleFeedbackPacket(msg);
    }
}

void PhoneCamClient::handleFeedbackPacket(const ControlMessage& msg) {
    auto action = abrController_.processFeedback(msg);
    if (action.tierChanged) {
        const auto& tier = abrController_.currentTier();
        sendJson(makeConnectMessage(tier.width, tier.height, tier.fps, mode_ == TransportMode::UDP ? "udp" : "tcp", mediaPort_));
        if (action.needPli) {
            sendJson(makePliMessage());
        }
    }
}

void PhoneCamClient::controlThreadFunc() {
    std::vector<uint8_t> buffer(65536);
    
    if (mode_ == TransportMode::UDP) {
        while (running_) {
            if (state_.load() == ClientState::Reconnecting) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            sockaddr_in sender{};
#if defined(_WIN32)
            int senderLen = sizeof(sender);
#else
            socklen_t senderLen = sizeof(sender);
#endif
            int bytes = recvfrom(controlSocket_, reinterpret_cast<char*>(buffer.data()), static_cast<int>(buffer.size()), 0,
                                 reinterpret_cast<sockaddr*>(&sender), &senderLen);
            if (bytes <= 0) {
                if (running_ && state_.load() == ClientState::Streaming) {
#if defined(_WIN32)
                    int err = WSAGetLastError();
                    if (err != WSAETIMEDOUT && err != WSAEWOULDBLOCK) {
                        performReconnection();
                    }
#else
                    if (errno != EAGAIN && errno != EWOULDBLOCK) {
                        performReconnection();
                    }
#endif
                }
                continue;
            }
            updateLastPacketTime();
            if (bytes == 32 && buffer[0] == 'F' && buffer[1] == 'B') {
                ControlMessage msg;
                if (parseBinaryFeedback(buffer.data(), bytes, msg)) {
                    handleFeedbackPacket(msg);
                }
            } else {
                buffer[bytes] = '\0';
                handleControlMessage(std::string(reinterpret_cast<char*>(buffer.data()), bytes));
            }
        }
    } else {
        while (running_) {
            if (state_.load() == ClientState::Reconnecting) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            uint8_t header[6];
            int bytesRead = 0;
            bool readFailed = false;
            while (bytesRead < 6 && running_) {
                int bytes = recv(controlSocket_, reinterpret_cast<char*>(header + bytesRead), 6 - bytesRead, 0);
                if (bytes <= 0) {
                    if (running_ && state_.load() == ClientState::Streaming) {
#if defined(_WIN32)
                        int err = WSAGetLastError();
                        if (err != WSAETIMEDOUT && err != WSAEWOULDBLOCK) {
                            performReconnection();
                            readFailed = true;
                            break;
                        }
#else
                        if (errno != EAGAIN && errno != EWOULDBLOCK) {
                            performReconnection();
                            readFailed = true;
                            break;
                        }
#endif
                    } else if (!running_) {
                        return;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    continue;
                }
                bytesRead += bytes;
            }
            if (readFailed || bytesRead < 6) continue;

            uint8_t channel = header[0];
            uint32_t length = (static_cast<uint32_t>(header[2]) << 24) |
                              (static_cast<uint32_t>(header[3]) << 16) |
                              (static_cast<uint32_t>(header[4]) << 8) |
                              static_cast<uint32_t>(header[5]);

            std::vector<uint8_t> payload(length);
            uint32_t payloadRead = 0;
            while (payloadRead < length && running_) {
                int bytes = recv(controlSocket_, reinterpret_cast<char*>(payload.data() + payloadRead), length - payloadRead, 0);
                if (bytes <= 0) {
                    if (running_ && state_.load() == ClientState::Streaming) {
#if defined(_WIN32)
                        int err = WSAGetLastError();
                        if (err != WSAETIMEDOUT && err != WSAEWOULDBLOCK) {
                            performReconnection();
                            readFailed = true;
                            break;
                        }
#else
                        if (errno != EAGAIN && errno != EWOULDBLOCK) {
                            performReconnection();
                            readFailed = true;
                            break;
                        }
#endif
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    continue;
                }
                payloadRead += bytes;
            }
            if (readFailed || payloadRead < length) continue;

            updateLastPacketTime();
            if (channel == 0x01) {
                if (payload.size() == 32 && payload[0] == 'F' && payload[1] == 'B') {
                    ControlMessage msg;
                    if (parseBinaryFeedback(payload.data(), payload.size(), msg)) {
                        handleFeedbackPacket(msg);
                    }
                } else {
                    handleControlMessage(std::string(reinterpret_cast<char*>(payload.data()), length));
                }
            } else if (channel == 0x02) {
                {
                    std::lock_guard<std::mutex> lock(statsMutex_);
                    totalPacketsReceived_++;
                    totalBytesReceived_ += length + 6;
                }
                if (dumpRtp_) {
                    dumpRtpPacket(payload.data(), payload.size());
                }
                depacketizer_.feedPacket(payload.data(), payload.size());
            }
        }
    }
}

void PhoneCamClient::mediaThreadFunc() {
    std::vector<uint8_t> buffer(65536);
    while (running_) {
        if (state_.load() == ClientState::Reconnecting) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        int bytes = recv(mediaSocket_, reinterpret_cast<char*>(buffer.data()), static_cast<int>(buffer.size()), 0);
        if (bytes <= 0) {
            if (running_ && state_.load() == ClientState::Streaming) {
#if defined(_WIN32)
                int err = WSAGetLastError();
                if (err != WSAETIMEDOUT && err != WSAEWOULDBLOCK) {
                    performReconnection();
                }
#else
                if (errno != EAGAIN && errno != EWOULDBLOCK) {
                    performReconnection();
                }
#endif
            }
            continue;
        }
        
        updateLastPacketTime();
        {
            std::lock_guard<std::mutex> lock(statsMutex_);
            totalPacketsReceived_++;
            totalBytesReceived_ += bytes;
        }
        if (dumpRtp_) {
            dumpRtpPacket(buffer.data(), bytes);
        }
        depacketizer_.feedPacket(buffer.data(), bytes);
    }
}

void PhoneCamClient::keepaliveThreadFunc() {
    auto lastPing = std::chrono::steady_clock::now();
    auto lastFeedback = std::chrono::steady_clock::now();

    while (running_) {
        auto now = std::chrono::steady_clock::now();

        if (state_.load() == ClientState::Streaming) {
            auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastPacketReceivedTime_).count();
            if (elapsedMs > 1500) {
                performReconnection();
            }
        }

        if (state_.load() == ClientState::Streaming) {
            if (now - lastPing >= std::chrono::seconds(1)) {
                uint64_t nowMs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
                sendJson(makePingMessage(nowMs));
                lastPing = now;
            }
            if (now - lastFeedback >= std::chrono::milliseconds(500)) {
                RtpHevcDepacketizer::Stats depStats = depacketizer_.statsSnapshotAndReset();
                {
                    std::lock_guard<std::mutex> lock(statsMutex_);
                    packetsLost_ += depStats.packetsLost;
                    nackRecoveries_ += depStats.nackRecoveries;
                    currentJitterMs_ = depStats.jitter / 90.0;
                }
                double lossFraction = 0.0;
                if (depStats.packetsReceived + depStats.packetsLost > 0) {
                    lossFraction = static_cast<double>(depStats.packetsLost) / (depStats.packetsReceived + depStats.packetsLost);
                }
                if (mode_ == TransportMode::UDP) {
                    feedbackSeq_++;
                    uint32_t tsEcho = static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
                    double rtt = currentRttMs_.load();
                    if (rtt <= 0.0) rtt = 15.0;
                    auto binFb = makeBinaryFeedback(feedbackSeq_, lossFraction, static_cast<uint16_t>(depStats.nackRecoveries), currentJitterMs_, rtt, 0.0, tsEcho);
                    sendBinary(binFb);
                    sendJson(makeFeedbackMessageV11(lossFraction, currentJitterMs_, static_cast<double>(depStats.nackRecoveries), rtt, 0.0, abrController_.congestionState(), tsEcho, feedbackSeq_));
                }
                lastFeedback = now;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

void PhoneCamClient::playoutThreadFunc() {
    PlayoutFrame frame;
    while (running_) {
        if (playoutBuffer_.pop(frame, std::chrono::milliseconds(10))) {
            {
                std::lock_guard<std::mutex> lock(statsMutex_);
                framesReceivedInInterval_++;
            }

            auto now = std::chrono::steady_clock::now();
            if (!hasFirstTimestamp_) {
                firstRtpTimestamp_ = frame.rtpTimestamp;
                firstFrameTime_ = now;
                hasFirstTimestamp_ = true;
            }
            double elapsedSec = static_cast<int32_t>(frame.rtpTimestamp - firstRtpTimestamp_) / 90000.0;
            auto estimatedCaptureTime = firstFrameTime_ + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(elapsedSec));
            double frameAgeMs = std::chrono::duration<double, std::milli>(now - estimatedCaptureTime).count();
            
            {
                std::lock_guard<std::mutex> lock(statsMutex_);
                runningFrameAgeMsSum_ += frameAgeMs;
                frameAgeCount_++;
            }

            recordLatencySample(frameAgeMs >= 0.0 ? frameAgeMs : 0.0);

            if (frameCallback_) {
                frameCallback_(frame.data.data(), frame.data.size(), frame.rtpTimestamp, frame.complete);
            }
        }
    }
}

void PhoneCamClient::recordLatencySample(double latencyMs) {
    latencyTracker_.addSample(latencyMs);
}

void PhoneCamClient::reportDecodedFrame(uint32_t) {
    std::lock_guard<std::mutex> lock(statsMutex_);
    framesDecoded_++;
}

PhoneCamClient::ClientStats PhoneCamClient::getStats() {
    std::lock_guard<std::mutex> lock(statsMutex_);
    ClientStats stats;
    stats.networkPackets = totalPacketsReceived_;
    stats.networkBytes = totalBytesReceived_;
    uint64_t totalExpected = totalPacketsReceived_ + packetsLost_;
    stats.lossPercent = totalExpected > 0 ? (100.0 * packetsLost_) / totalExpected : 0.0;
    stats.nackRecoveries = nackRecoveries_;
    stats.jitterMs = currentJitterMs_;

    auto now = std::chrono::steady_clock::now();
    double duration = std::chrono::duration<double>(now - lastStatsTime_).count();
    if (duration > 0.0) {
        lastNetworkFps_ = framesReceivedInInterval_ / duration;
        lastDecodeFps_ = framesDecoded_ / duration;
        framesReceivedInInterval_ = 0;
        framesDecoded_ = 0;
        lastStatsTime_ = now;
    }
    stats.networkFps = lastNetworkFps_;
    stats.decodeFps = lastDecodeFps_;

    if (frameAgeCount_ > 0) {
        stats.avgFrameAgeMs = runningFrameAgeMsSum_ / frameAgeCount_;
        runningFrameAgeMsSum_ = 0.0;
        frameAgeCount_ = 0;
    } else {
        stats.avgFrameAgeMs = 0.0;
    }

    latencyTracker_.getPercentiles(stats.p50LatencyMs, stats.p95LatencyMs);
    stats.currentTierIndex = abrController_.currentTierIndex();
    stats.currentBitrate = abrController_.currentBitrate();
    stats.congestionState = abrController_.congestionState();
    return stats;
}

} // namespace phonecam

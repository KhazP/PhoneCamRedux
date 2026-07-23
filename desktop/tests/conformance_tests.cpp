#include <iostream>
#include <fstream>
#include <string>
#include <vector>
#include <sstream>
#include <cassert>
#include <cstdlib>
#include <thread>
#include <map>
#include "discovery.h"
#include "phonecam_beacon.h"
#include "control_parser.h"
#include "rtp_hevc.h"
#include "playout_buffer.h"
#include "phonecam_client.h"
#include "transport_policy.h"
#include "../macos/src/phonecam_ipc.h"

// Helper to convert hex string to bytes
std::vector<uint8_t> hexToBytes(const std::string& hex) {
    std::vector<uint8_t> bytes;
    for (size_t i = 0; i < hex.length(); i += 2) {
        if (i + 1 < hex.length()) {
            std::string byteString = hex.substr(i, 2);
            uint8_t byte = static_cast<uint8_t>(strtol(byteString.c_str(), nullptr, 16));
            bytes.push_back(byte);
        }
    }
    return bytes;
}

std::string readFile(const std::string& filepath) {
    std::ifstream file(filepath);
    if (!file.is_open()) {
        throw std::runtime_error("Could not open file: " + filepath);
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    std::string s = buffer.str();
    // Trim whitespace
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) {
        s.pop_back();
    }
    return s;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: conformance-tests <vectors_directory>\n";
        return 1;
    }
    std::string dir = argv[1];
    if (dir.back() != '/' && dir.back() != '\\') {
        dir += "/";
    }

    std::cout << "Running conformance tests using vectors from: " << dir << "\n";

    try {
        // Test 1: Connect Message
        {
            std::string jsonStr = readFile(dir + "handshake_connect.hex");
            phonecam::ControlMessage msg = phonecam::parseControlMessage(jsonStr);
            assert(msg.version == "1.0");
            assert(msg.type == "connect");
            assert(msg.width == 3840);
            assert(msg.height == 2160);
            assert(msg.fps == 60);
            assert(msg.transport == "udp");
            assert(msg.streamPort == 5004);
            std::cout << "[PASS] Parse handshake_connect\n";
        }

        // Test 2: Connect Ack Message
        {
            std::string jsonStr = readFile(dir + "handshake_connect_ack.hex");
            phonecam::ControlMessage msg = phonecam::parseControlMessage(jsonStr);
            assert(msg.version == "1.0");
            assert(msg.type == "connect_ack");
            assert(msg.status == "success");
            assert(msg.width == 3840);
            assert(msg.height == 2160);
            assert(msg.fps == 60);
            assert(msg.bitrate == 35000000);
            std::cout << "[PASS] Parse handshake_connect_ack\n";
        }

        // Test 3: NACK Message
        {
            std::string jsonStr = readFile(dir + "nack_request.hex");
            phonecam::ControlMessage msg = phonecam::parseControlMessage(jsonStr);
            assert(msg.version == "1.0");
            assert(msg.type == "nack");
            assert(msg.seqs.size() == 2);
            assert(msg.seqs[0] == 8001);
            assert(msg.seqs[1] == 8002);
            std::cout << "[PASS] Parse nack_request\n";
        }

        // Test 4: Generation helpers
        {
            std::string conn = phonecam::makeConnectMessage(1920, 1080, 30, "tcp", 0);
            phonecam::ControlMessage msg = phonecam::parseControlMessage(conn);
            assert(msg.type == "connect");
            assert(msg.width == 1920);
            assert(msg.height == 1080);
            assert(msg.fps == 30);
            assert(msg.transport == "tcp");
            assert(msg.streamPort == 0);

            std::string start = phonecam::makeStartMessage();
            assert(phonecam::parseControlMessage(start).type == "start");

            std::string stop = phonecam::makeStopMessage();
            assert(phonecam::parseControlMessage(stop).type == "stop");

            std::string ping = phonecam::makePingMessage();
            assert(phonecam::parseControlMessage(ping).type == "ping");

            std::string nack = phonecam::makeNackMessage({100, 200});
            auto nackMsg = phonecam::parseControlMessage(nack);
            assert(nackMsg.type == "nack");
            assert(nackMsg.seqs.size() == 2 && nackMsg.seqs[0] == 100 && nackMsg.seqs[1] == 200);

            std::string pli = phonecam::makePliMessage();
            assert(phonecam::parseControlMessage(pli).type == "pli");

            std::string feedback = phonecam::makeFeedbackMessage(0.05, 4.5);
            auto fbMsg = phonecam::parseControlMessage(feedback);
            assert(fbMsg.type == "feedback");
            assert(fbMsg.lossFraction == 0.05);
            assert(fbMsg.jitterMs == 4.5);

            std::cout << "[PASS] Message generation and round-trip\n";
        }

        // Test 5: Depacketizer - Single NAL
        {
            std::string hexStr = readFile(dir + "rtp_single_nal.hex");
            std::vector<uint8_t> pkt = hexToBytes(hexStr);
            
            phonecam::RtpHevcDepacketizer depack;
            std::vector<uint8_t> result;
            depack.setAccessUnitCallback([&result](const uint8_t* data, size_t len, uint32_t, bool) {
                result.assign(data, data + len);
            });

            depack.feedPacket(pkt.data(), pkt.size());
            depack.flushAll();
            // Expected Annex B prefix + NAL payload
            std::vector<uint8_t> expected = {0x00, 0x00, 0x00, 0x01, 0x40, 0x01, 0x00, 0x11, 0x22, 0x33};
            assert(result == expected);
            std::cout << "[PASS] Depacketize single NAL\n";
        }

        // Test 6: Depacketizer - Fragmented NAL (FU)
        {
            std::string startHex = readFile(dir + "rtp_fu_start.hex");
            std::string endHex = readFile(dir + "rtp_fu_end.hex");
            
            std::vector<uint8_t> pktStart = hexToBytes(startHex);
            std::vector<uint8_t> pktEnd = hexToBytes(endHex);

            phonecam::RtpHevcDepacketizer depack;
            std::vector<uint8_t> result;
            depack.setAccessUnitCallback([&result](const uint8_t* data, size_t len, uint32_t, bool) {
                result.assign(data, data + len);
            });

            depack.feedPacket(pktStart.data(), pktStart.size());
            assert(result.empty()); // Not complete yet

            depack.feedPacket(pktEnd.data(), pktEnd.size());
            std::vector<uint8_t> expected = {0x00, 0x00, 0x00, 0x01, 0x26, 0x01, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
            assert(result == expected);
            std::cout << "[PASS] Depacketize fragmented FU NAL\n";
        }

        // Test 7: Discovery Self-Tests
        {
            int rc = phonecam::runDiscoverySelfTest("123456");
            assert(rc == 0);
            rc = phonecam::runPairCodeMismatchSelfTest();
            assert(rc == 0);
            rc = phonecam::runAutoDiscoverySelectionSelfTest();
            assert(rc == 0);

            phonecam::DiscoveredPhoneDevice dev1;
            dev1.deviceId = "id1";
            dev1.deviceName = "TargetPhone";
            dev1.ip = "192.168.1.50";

            phonecam::DiscoveredPhoneDevice dev2;
            dev2.deviceId = "id2";
            dev2.deviceName = "OtherPhone";
            dev2.ip = "192.168.1.51";

            std::vector<phonecam::DiscoveredPhoneDevice> list2 = {dev1, dev2};
            auto selectedMatch = phonecam::selectDeviceFromList(list2, "TargetPhone", false);
            assert(selectedMatch.deviceId == "id1");

            std::vector<phonecam::DiscoveredPhoneDevice> list1 = {dev1};
            auto selectedSingleMatch = phonecam::selectDeviceFromList(list1, "TargetPhone", false);
            assert(selectedSingleMatch.deviceId == "id1");

            std::cout << "[PASS] Discovery self-tests\n";
        }

        // Test 8: Sequence wrap and NACK recovery under loss
        {
            phonecam::RtpHevcDepacketizer depack;
            std::vector<uint16_t> nackedSeqs;
            depack.setNackCallback([&nackedSeqs](const std::vector<uint16_t>& seqs) {
                nackedSeqs.insert(nackedSeqs.end(), seqs.begin(), seqs.end());
            });
            
            auto makeDummyRtp = [](uint16_t seq, uint32_t ts) {
                std::vector<uint8_t> pkt(12 + 2);
                pkt[0] = 0x80;
                pkt[1] = 0x60;
                pkt[2] = (seq >> 8) & 0xFF;
                pkt[3] = seq & 0xFF;
                pkt[4] = (ts >> 24) & 0xFF;
                pkt[5] = (ts >> 16) & 0xFF;
                pkt[6] = (ts >> 8) & 0xFF;
                pkt[7] = ts & 0xFF;
                pkt[8] = 0; pkt[9] = 0; pkt[10] = 0; pkt[11] = 1;
                pkt[12] = 1 << 1;
                pkt[13] = 1;
                return pkt;
            };

            uint16_t seq = 0;
            uint32_t ts = 1000;
            const uint32_t totalPackets = 140000;
            uint64_t expectedReceived = 0;
            
            std::map<uint16_t, std::vector<uint8_t>> lostPackets;
            
            for (uint32_t i = 0; i < totalPackets; ++i) {
                auto pkt = makeDummyRtp(seq, ts);
                
                if (i % 1000 == 500) {
                    lostPackets[seq] = pkt;
                } else {
                    depack.feedPacket(pkt.data(), pkt.size());
                    expectedReceived++;
                }
                
                if (!nackedSeqs.empty()) {
                    for (auto nackSeq : nackedSeqs) {
                        auto it = lostPackets.find(nackSeq);
                        if (it != lostPackets.end()) {
                            depack.feedPacket(it->second.data(), it->second.size());
                            expectedReceived++;
                            lostPackets.erase(it);
                        }
                    }
                    nackedSeqs.clear();
                }

                seq++;
                if (i % 54 == 0) {
                    ts += 90000 / 60;
                }
            }
            
            depack.flushAll();
            
            auto stats = depack.statsSnapshotAndReset();
            assert(stats.packetsReceived == expectedReceived);
            assert(lostPackets.empty());
            assert(stats.nackRecoveries == 140);
            
            std::cout << "[PASS] Sequence wrap and NACK recovery under loss (140,000 packets)\n";
        }

        // Test 9: NACK retry limit and give-up logic
        {
            phonecam::RtpHevcDepacketizer depack;
            std::vector<uint16_t> nackedSeqs;
            depack.setNackCallback([&nackedSeqs](const std::vector<uint16_t>& seqs) {
                nackedSeqs.insert(nackedSeqs.end(), seqs.begin(), seqs.end());
            });
            
            auto makeDummyRtp = [](uint16_t seq, uint32_t ts) {
                std::vector<uint8_t> pkt(12 + 2);
                pkt[0] = 0x80; pkt[1] = 0x60;
                pkt[2] = (seq >> 8) & 0xFF; pkt[3] = seq & 0xFF;
                pkt[4] = (ts >> 24) & 0xFF; pkt[5] = (ts >> 16) & 0xFF; pkt[6] = (ts >> 8) & 0xFF; pkt[7] = ts & 0xFF;
                pkt[8] = 0; pkt[9] = 0; pkt[10] = 0; pkt[11] = 1;
                pkt[12] = 1 << 1; pkt[13] = 1;
                return pkt;
            };

            auto pkt0 = makeDummyRtp(0, 1000);
            depack.feedPacket(pkt0.data(), pkt0.size());
            
            for (uint16_t seq = 2; seq <= 50; ++seq) {
                auto pkt = makeDummyRtp(seq, 1000);
                depack.feedPacket(pkt.data(), pkt.size());
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
            }
            
            auto stats = depack.statsSnapshotAndReset();
            assert(stats.packetsLost >= 1);
            std::cout << "[PASS] NACK retry limit and give-up logic\n";
        }

        // Test 10: 32-byte Binary Feedback Packing, CRC32, and Unpacking
        {
            auto binFb = phonecam::makeBinaryFeedback(1024, 0.015, 12, 4.5, 18.5, 1.2, 34567890);
            assert(binFb.size() == 32);
            phonecam::ControlMessage parsedMsg;
            bool ok = phonecam::parseBinaryFeedback(binFb.data(), binFb.size(), parsedMsg);
            assert(ok);
            assert(parsedMsg.isBinaryFeedback);
            assert(parsedMsg.feedbackSeq == 1024);
            assert(std::abs(parsedMsg.lossFraction - 0.015) < 0.001);
            assert(parsedMsg.nackCount == 12);
            assert(std::abs(parsedMsg.jitterMs - 4.5) < 0.05);
            assert(std::abs(parsedMsg.rttMs - 18.5) < 0.05);
            assert(std::abs(parsedMsg.arrivalDeltaMs - 1.2) < 0.05);
            assert(parsedMsg.congestionState == "normal");
            assert(parsedMsg.timestampEcho == 34567890);
            std::cout << "[PASS] 32-byte Binary feedback format & CRC32 verification\n";
        }

        // Test 11: Extended JSON v1.1 Feedback Parsing
        {
            std::string jsonV11 = phonecam::makeFeedbackMessageV11(0.02, 5.0, 15.0, 20.0, 18.0, "overuse", 123456, 500);
            phonecam::ControlMessage msg = phonecam::parseControlMessage(jsonV11);
            assert(msg.version == "1.1");
            assert(msg.type == "feedback");
            assert(msg.feedbackSeq == 500);
            assert(msg.lossFraction == 0.02);
            assert(msg.jitterMs == 5.0);
            assert(msg.nackRate == 15.0);
            assert(msg.rttMs == 20.0);
            assert(msg.arrivalDeltaMs == 18.0);
            assert(msg.congestionState == "overuse");
            assert(msg.timestampEcho == 123456);
            std::cout << "[PASS] JSON v1.1 Extended feedback parsing\n";
        }

        // Test 12: 4-Tier Bitrate Adaptation Ladder & Delay Overuse Detection
        {
            phonecam::AbrController abr;
            assert(abr.currentTierIndex() == 0); // Tier 0: 4K60
            assert(abr.currentBitrate() == 35000000);

            // Test Emergency Step-Down on heavy loss (loss > 5%)
            phonecam::ControlMessage emergencyFb;
            emergencyFb.lossFraction = 0.08;
            auto action = abr.processFeedback(emergencyFb);
            assert(action.tierChanged || action.bitrateChanged);
            assert(action.newBitrate < 35000000);

            // Test Delay Overuse Detection
            phonecam::ControlMessage overuseFb;
            overuseFb.arrivalDeltaMs = 25.0; // > 15ms -> overuse
            overuseFb.congestionState = "overuse";
            abr.processFeedback(overuseFb);
            abr.processFeedback(overuseFb);
            auto actionOveruse = abr.processFeedback(overuseFb);
            assert(abr.congestionState() == "overuse");
            assert(actionOveruse.tierChanged || actionOveruse.bitrateChanged);

            std::cout << "[PASS] 4-Tier ABR Adaptation & Delay Overuse Detection\n";
        }

        // Test 13: Latency Percentile Tracker (p50 / p95)
        {
            phonecam::LatencyTracker tracker(1000);
            for (int i = 1; i <= 100; ++i) {
                tracker.addSample(static_cast<double>(i));
            }
            double p50 = 0.0, p95 = 0.0;
            tracker.getPercentiles(p50, p95);
            assert(std::abs(p50 - 50.0) <= 1.5);
            assert(std::abs(p95 - 95.0) <= 1.5);
            std::cout << "[PASS] Latency percentile calculation (p50/p95)\n";
        }

        // Test 14: RTP Header Extension Capture Timestamp Extraction
        {
            phonecam::RtpHevcDepacketizer depack;
            uint32_t capturedTs = 0;
            depack.setAccessUnitCallback([&capturedTs](const uint8_t*, size_t, uint32_t, bool, uint32_t capTs) {
                capturedTs = capTs;
            });

            // Create RTP packet with RFC 5285 one-byte extension profile 0xBEDE
            std::vector<uint8_t> pkt(12 + 8 + 2);
            pkt[0] = 0x90; // V=2, X=1 (extension bit set)
            pkt[1] = 0x80 | 0x60; // M=1
            pkt[2] = 0x00; pkt[3] = 0x01; // seq = 1
            pkt[4] = 0x00; pkt[5] = 0x00; pkt[6] = 0x03; pkt[7] = 0xE8; // timestamp
            // Header extension header: Profile 0xBEDE, length = 1 (32-bit word)
            pkt[12] = 0xBE; pkt[13] = 0xDE;
            pkt[14] = 0x00; pkt[15] = 0x01;
            // Extension payload: 32-bit timestamp = 12345678 (0x00BC614E)
            pkt[16] = 0x00; pkt[17] = 0xBC; pkt[18] = 0x61; pkt[19] = 0x4E;
            // HEVC NAL
            pkt[20] = 1 << 1; pkt[21] = 1;

            depack.feedPacket(pkt.data(), pkt.size());
            depack.flushAll();

            assert(capturedTs == 12345678);
            std::cout << "[PASS] RTP header extension timestamp extraction\n";
        }

        // Test 15: PlayoutBuffer 32-bit RTP Timestamp Wraparound Sorting
        {
            phonecam::PlayoutBuffer buffer(0); // 0ms delay for immediate playout
            std::vector<uint8_t> data1 = {1}, data2 = {2}, data3 = {3};
            
            // Push frames in order: 0xFFFFFF00, 0xFFFFFFFF, 0x0000000A (rollover)
            buffer.push(data1, 0xFFFFFF00, true);
            buffer.push(data2, 0xFFFFFFFF, true);
            buffer.push(data3, 0x0000000A, true); // 32-bit wrapped timestamp

            phonecam::PlayoutFrame f1, f2, f3;
            bool ok1 = buffer.pop(f1, std::chrono::milliseconds(100));
            bool ok2 = buffer.pop(f2, std::chrono::milliseconds(100));
            bool ok3 = buffer.pop(f3, std::chrono::milliseconds(100));

            assert(ok1 && f1.rtpTimestamp == 0xFFFFFF00);
            assert(ok2 && f2.rtpTimestamp == 0xFFFFFFFF);
            assert(ok3 && f3.rtpTimestamp == 0x0000000A);

            // Test out-of-order frame insertion across 32-bit rollover
            phonecam::PlayoutBuffer buffer2(0);
            buffer2.push(data3, 0x0000000A, true); // 32-bit wrapped timestamp pushed out of order
            buffer2.push(data1, 0xFFFFFF00, true); // Earlier timestamp
            buffer2.push(data2, 0xFFFFFFFF, true); // Mid timestamp

            phonecam::PlayoutFrame o1, o2, o3;
            bool ook1 = buffer2.pop(o1, std::chrono::milliseconds(100));
            bool ook2 = buffer2.pop(o2, std::chrono::milliseconds(100));
            bool ook3 = buffer2.pop(o3, std::chrono::milliseconds(100));

            assert(ook1 && o1.rtpTimestamp == 0xFFFFFF00);
            assert(ook2 && o2.rtpTimestamp == 0xFFFFFFFF);
            assert(ook3 && o3.rtpTimestamp == 0x0000000A);
            std::cout << "[PASS] PlayoutBuffer 32-bit RTP timestamp wraparound sorting\n";
        }

        // Test 16: PhoneCamClient ClientState and Reconnection State Machine
        {
            phonecam::PhoneCamClient client(phonecam::TransportMode::UDP, "127.0.0.1", 47822, 5004);
            assert(client.getState() == phonecam::ClientState::Disconnected);
            client.start(1920, 1080, 60);
            assert(client.getState() == phonecam::ClientState::Handshaking || client.getState() == phonecam::ClientState::Connecting);
            client.stop();
            assert(client.getState() == phonecam::ClientState::Disconnected);
            std::cout << "[PASS] PhoneCamClient state machine lifecycle\n";
        }

        // Test 17: Wi-Fi First Transport Selection Policy Matrix (Cases 1 - 5)
        {
            // Case 1: Wi-Fi available, USB connected -> Wi-Fi chosen
            auto d1 = phonecam::evaluateTransportPolicy(false, true, "192.168.1.220", true, "127.0.0.1", false, false, "", false);
            assert(d1.physicalLink == phonecam::PhysicalLink::WiFi);
            assert(d1.mediaTransport == phonecam::MediaTransport::RtpUdp);
            assert(d1.priority == phonecam::TransportPriority::PrimaryWiFi);
            assert(d1.targetHost == "192.168.1.220");

            // Case 2: Wi-Fi available, no USB -> Wi-Fi chosen
            auto d2 = phonecam::evaluateTransportPolicy(false, true, "192.168.1.220", false, "", false, false, "", false);
            assert(d2.physicalLink == phonecam::PhysicalLink::WiFi);
            assert(d2.mediaTransport == phonecam::MediaTransport::RtpUdp);

            // Case 3: Wi-Fi unavailable (timed out), USB available -> USB fallback selected
            auto d3 = phonecam::evaluateTransportPolicy(false, false, "", true, "127.0.0.1", false, false, "", false);
            assert(d3.physicalLink == phonecam::PhysicalLink::UsbAdb);
            assert(d3.mediaTransport == phonecam::MediaTransport::MultiplexedTcp);
            assert(d3.priority == phonecam::TransportPriority::SecondaryUsbFallback);

            // Case 4: User explicitly passes --auto-usb -> USB selected immediately
            auto d4 = phonecam::evaluateTransportPolicy(true, true, "192.168.1.220", true, "127.0.0.1", false, false, "", false);
            assert(d4.physicalLink == phonecam::PhysicalLink::UsbAdb);
            assert(d4.mediaTransport == phonecam::MediaTransport::MultiplexedTcp);

            // Case 5: Explicit --connect PHONE_IP -> Wi-Fi UDP selected
            auto d5 = phonecam::evaluateTransportPolicy(false, false, "", false, "", false, true, "192.168.1.220", false);
            assert(d5.physicalLink == phonecam::PhysicalLink::WiFi);
            assert(d5.mediaTransport == phonecam::MediaTransport::RtpUdp);
            assert(d5.targetHost == "192.168.1.220");

            std::cout << "[PASS] Transport selection policy matrix (Wi-Fi first priority)\n";
        }

        // Test 18: macOS CoreMediaIO IPC Protocol Header Validation & Serialization
        {
            phonecam::PhoneCamIPCHeader header;
            header.magic = phonecam::PHONECAM_IPC_MAGIC;
            header.messageType = static_cast<uint32_t>(phonecam::PhoneCamIPCMessageType::Frame);
            header.width = 3840;
            header.height = 2160;
            header.pixelFormat = static_cast<uint32_t>(phonecam::PhoneCamIPCPixelFormat::BGRA);
            header.payloadSize = 3840 * 2160 * 4;
            header.frameNumber = 1234;
            header.timestampNs = 1000000000ULL;
            header.rtpTimestamp = 90000;

            assert(phonecam::validateIPCHeader(header));
            assert(header.magic == 0x5043414D);
            assert(header.width == 3840);
            assert(header.height == 2160);
            assert(sizeof(phonecam::PhoneCamIPCHeader) == 44);

            // Test invalid header magic
            phonecam::PhoneCamIPCHeader badMagic = header;
            badMagic.magic = 0xDEADBEEF;
            assert(!phonecam::validateIPCHeader(badMagic));

            // Test invalid dimensions
            phonecam::PhoneCamIPCHeader badDim = header;
            badDim.width = 0;
            assert(!phonecam::validateIPCHeader(badDim));

            // Test excessive payload size
            phonecam::PhoneCamIPCHeader badPayload = header;
            badPayload.payloadSize = 100 * 1024 * 1024;
            assert(!phonecam::validateIPCHeader(badPayload));

            std::cout << "[PASS] macOS CoreMediaIO IPC header validation & serialization\n";
        }

        std::cout << "All conformance tests passed successfully!\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Test failed with exception: " << e.what() << "\n";
        return 1;
    }
}

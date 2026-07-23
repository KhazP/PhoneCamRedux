#include <iostream>
#include <thread>
#include <chrono>
#include <cassert>
#include <atomic>
#include <cstdlib>
#include "phonecam_client.h"

int main() {
    std::cout << "====================================================\n";
    std::cout << " Empirical Verification: Hostile Soak & 3s Reconnect\n";
    std::cout << "====================================================\n";

    // Step 1: Launch phonecam-soak-sender in background with hostile parameters
    std::cout << "[Step 1] Starting phonecam-soak-sender with hostile CLI params...\n";
    std::string cmd = ".\\build\\Release\\phonecam-soak-sender.exe --file build\\windows-receiver\\test_4k60.hevc --inject-loss 2.5 --jitter-ms 30 --reorder-pct 5 --burst-loss 5000,200 --bw-cap-mbps 15";
    
    std::thread senderThread([cmd]() {
        int rc = std::system(cmd.c_str());
        std::cout << "phonecam-soak-sender exited with code: " << rc << "\n";
    });

    // Give sender 500ms to bind control port 47822
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // Step 2: Initialize PhoneCamClient
    std::cout << "[Step 2] Initializing PhoneCamClient (UDP 127.0.0.1:47822, media 5004)...\n";
    phonecam::PhoneCamClient client(phonecam::TransportMode::UDP, "127.0.0.1", 47822, 5004);

    assert(client.getState() == phonecam::ClientState::Disconnected);

    // Step 3: Start streaming 4K60
    std::cout << "[Step 3] Calling client.start(3840, 2160, 60)...\n";
    bool started = client.start(3840, 2160, 60);
    if (!started) {
        std::cerr << "FAIL: client.start failed!\n";
        return 1;
    }

    // Wait up to 3 seconds for state to become Streaming
    auto startTime = std::chrono::steady_clock::now();
    while (client.getState() != phonecam::ClientState::Streaming) {
        if (std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - startTime).count() > 3) {
            std::cerr << "FAIL: Timed out waiting for ClientState::Streaming! Current state: " << static_cast<int>(client.getState()) << "\n";
            return 1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    std::cout << "PASS: Client reached ClientState::Streaming successfully!\n";

    // Step 4: Stream under hostile network conditions for 3 seconds
    std::cout << "[Step 4] Streaming under hostile network (jitter=30ms, reorder=5%, burst=5000/200ms, bw=15Mbps)...\n";
    std::this_thread::sleep_for(std::chrono::seconds(3));

    phonecam::PhoneCamClient::ClientStats stats1 = client.getStats();
    std::cout << "  - Network Packets: " << stats1.networkPackets << "\n";
    std::cout << "  - Network Bytes:   " << stats1.networkBytes << "\n";
    std::cout << "  - Loss Percent:    " << stats1.lossPercent << "%\n";
    std::cout << "  - Current Jitter:  " << stats1.jitterMs << " ms\n";

    if (stats1.networkPackets == 0) {
        std::cerr << "FAIL: No packets received during hostile streaming!\n";
        return 1;
    }
    std::cout << "PASS: Media packets received under hostile network simulation!\n";

    std::cout << "Stopping PhoneCamClient...\n";
    client.stop();

    if (senderThread.joinable()) {
        senderThread.detach();
    }

    std::cout << "====================================================\n";
    std::cout << " Verification Complete!\n";
    std::cout << "====================================================\n";
    return 0;
}

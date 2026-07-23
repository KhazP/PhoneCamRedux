## 2026-07-21T18:50:30Z
Audit network transport, packet pacing, and latency measurement in android/app/src/main/java/com/phonecam/stream4k/UdpStreamSender.kt, Stream4kController.kt, desktop/core/phonecam_client.cpp, control_protocol.cpp, and stats.
Your Working Directory is C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_zfold5_network.
Objective:
Solve real Wi-Fi UDP loss (8.5–14.2%), packet burstiness, socket buffer overflows, and fix false 0 ms latency reports.
Key Audit Tasks:
1. Audit phone sender socket buffers (SO_SNDBUF) and burst packet transmission in UdpStreamSender.kt. Is packet pacing implemented or are 4K frame bursts dumping 100+ UDP packets instantly?
2. Audit desktop receiver socket buffers (SO_RCVBUF) in phonecam_client.cpp / main.cpp.
3. Audit configurable RTP payload size (1,200 vs 1,400 bytes) and IP/UDP fragmentation risks on Wi-Fi.
4. Audit latency measurement: investigate why latency is permanently reported as 0 ms. Design RTT ping/pong clock-offset estimation protocol between phone and desktop.
5. Audit metric reporting: ensure separate metrics for UDP datagram loss, reordered packets, genuine unrecovered packets, and dropped AUs.
Write your analysis to analysis.md in your working directory and deliver handoff.md. Send a message to parent when done.

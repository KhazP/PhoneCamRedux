import SwiftUI

class ContentViewModel: ObservableObject, StreamControllerListener {
    @Published var statusMessage: String = "Idle"
    @Published var metrics: StreamMetrics = StreamMetrics()
    @Published var isRunning: Bool = false
    @Published var selectedCamera: CameraPosition = .back {
        didSet {
            controller.setCameraPosition(selectedCamera)
        }
    }
    @Published var selectedCodec: VideoCodec = .hevc {
        didSet {
            if let ladder = availableLadders.first(where: { $0.codec == selectedCodec }) {
                controller.selectLadder(ladder)
            }
        }
    }

    private let controller = StreamController()

    let availableLadders: [Ladder] = [
        Ladder(width: 3840, height: 2160, fps: 60, bitrateBps: 35_000_000, name: "4K60 HEVC", codec: .hevc),
        Ladder(width: 3840, height: 2160, fps: 30, bitrateBps: 20_000_000, name: "4K30 HEVC", codec: .hevc),
        Ladder(width: 1920, height: 1080, fps: 60, bitrateBps: 12_000_000, name: "1080p60 HEVC", codec: .hevc),
        Ladder(width: 1920, height: 1080, fps: 30, bitrateBps: 6_000_000, name: "1080p30 HEVC", codec: .hevc),
        Ladder(width: 1920, height: 1080, fps: 60, bitrateBps: 15_000_000, name: "1080p60 H.264", codec: .h264),
        Ladder(width: 1920, height: 1080, fps: 30, bitrateBps: 8_000_000, name: "1080p30 H.264", codec: .h264),
        Ladder(width: 1920, height: 1080, fps: 30, bitrateBps: 25_000_000, name: "1080p30 MJPEG", codec: .mjpeg)
    ]

    init() {
        controller.listener = self
    }

    func toggleServer() {
        if isRunning {
            controller.stopControl()
            isRunning = false
        } else {
            controller.startControl()
            isRunning = true
        }
    }

    func selectLadder(_ ladder: Ladder) {
        selectedCodec = ladder.codec
        controller.selectLadder(ladder)
    }

    // MARK: - StreamControllerListener
    func streamControllerDidUpdateStatus(_ controller: StreamController, status: String) {
        DispatchQueue.main.async {
            self.statusMessage = status
        }
    }

    func streamControllerDidUpdateMetrics(_ controller: StreamController, metrics: StreamMetrics) {
        DispatchQueue.main.async {
            self.metrics = metrics
        }
    }
}

struct ContentView: View {
    @StateObject private var viewModel = ContentViewModel()

    var body: some View {
        ScrollView {
            VStack(spacing: 16) {
                Text("PhoneCam 4K Sender")
                    .font(.title2)
                    .bold()
                    .padding(.top)

                // UI Status Overlay
                VStack(alignment: .leading, spacing: 12) {
                    Text("Stream Metrics & Status Overlay")
                        .font(.headline)
                        .foregroundColor(.secondary)

                    HStack {
                        VStack(alignment: .leading, spacing: 6) {
                            Text("Transport:")
                                .font(.caption)
                                .foregroundColor(.secondary)
                            Text(viewModel.metrics.connectionMode)
                                .font(.subheadline)
                                .bold()
                        }
                        Spacer()
                        VStack(alignment: .trailing, spacing: 6) {
                            Text("ABR Tier:")
                                .font(.caption)
                                .foregroundColor(.secondary)
                            Text(viewModel.metrics.ladderTier)
                                .font(.subheadline)
                                .bold()
                        }
                    }

                    Divider()

                    HStack {
                        VStack(alignment: .leading, spacing: 6) {
                            Text("Streaming Status:")
                                .font(.caption)
                                .foregroundColor(.secondary)
                            Text(viewModel.metrics.streamingStatus)
                                .font(.subheadline)
                                .bold()
                                .foregroundColor(statusColor(viewModel.metrics.streamingStatus))
                        }
                        Spacer()
                        VStack(alignment: .trailing, spacing: 6) {
                            Text("Live FPS / Bitrate:")
                                .font(.caption)
                                .foregroundColor(.secondary)
                            Text(String(format: "%.1f FPS | %.1f Mbps", viewModel.metrics.liveFps, viewModel.metrics.liveBitrateMbps))
                                .font(.subheadline)
                                .bold()
                        }
                    }
                }
                .padding()
                .background(Color(.secondarySystemBackground))
                .cornerRadius(12)
                .padding(.horizontal)

                // Controls Section
                VStack(alignment: .leading, spacing: 12) {
                    Text("Capture & Codec Settings")
                        .font(.headline)
                        .foregroundColor(.secondary)

                    HStack {
                        Text("Camera:")
                            .font(.subheadline)
                        Spacer()
                        Picker("Camera", selection: $viewModel.selectedCamera) {
                            ForEach(CameraPosition.allCases, id: \.self) { pos in
                                Text(pos.rawValue).tag(pos)
                            }
                        }
                        .pickerStyle(SegmentedPickerStyle())
                        .frame(maxWidth: 200)
                    }

                    HStack {
                        Text("Codec Mode:")
                            .font(.subheadline)
                        Spacer()
                        Picker("Codec", selection: $viewModel.selectedCodec) {
                            ForEach(VideoCodec.allCases, id: \.self) { c in
                                Text(c.rawValue).tag(c)
                            }
                        }
                        .pickerStyle(SegmentedPickerStyle())
                        .frame(maxWidth: 220)
                    }
                }
                .padding()
                .background(Color(.secondarySystemBackground))
                .cornerRadius(12)
                .padding(.horizontal)

                VStack(alignment: .leading, spacing: 8) {
                    Text("Status Log:")
                        .font(.caption)
                        .foregroundColor(.secondary)
                    Text(viewModel.statusMessage)
                        .font(.footnote)
                        .padding(10)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .background(Color(.tertiarySystemBackground))
                        .cornerRadius(8)
                }
                .padding(.horizontal)

                Button(action: {
                    viewModel.toggleServer()
                }) {
                    Text(viewModel.isRunning ? "Stop Control Server" : "Start Control Server")
                        .font(.headline)
                        .foregroundColor(.white)
                        .frame(maxWidth: .infinity)
                        .padding()
                        .background(viewModel.isRunning ? Color.red : Color.blue)
                        .cornerRadius(10)
                }
                .padding()

                Spacer()
            }
            .padding()
        }
    }

    private func statusColor(_ status: String) -> Color {
        switch status {
        case "Streaming":
            return .green
        case "Reconnecting":
            return .orange
        default:
            return .gray
        }
    }
}

struct ContentView_Previews: PreviewProvider {
    static var previews: some View {
        ContentView()
    }
}

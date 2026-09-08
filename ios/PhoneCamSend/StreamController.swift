import Foundation
import Network

public struct StreamMetrics {
    public var connectionMode: String // "WiFi UDP" / "USB TCP"
    public var ladderTier: String     // "4K60" / "4K30" / "1080p60" / "1080p30"
    public var streamingStatus: String// "Idle" / "Streaming" / "Reconnecting"
    public var liveFps: Double
    public var liveBitrateMbps: Double

    public init(
        connectionMode: String = "WiFi UDP",
        ladderTier: String = "4K60",
        streamingStatus: String = "Idle",
        liveFps: Double = 0.0,
        liveBitrateMbps: Double = 0.0
    ) {
        self.connectionMode = connectionMode
        self.ladderTier = ladderTier
        self.streamingStatus = streamingStatus
        self.liveFps = liveFps
        self.liveBitrateMbps = liveBitrateMbps
    }
}

public protocol StreamControllerListener: AnyObject {
    func streamControllerDidUpdateStatus(_ controller: StreamController, status: String)
    func streamControllerDidUpdateMetrics(_ controller: StreamController, metrics: StreamMetrics)
}

public class StreamController: ControlClientDelegate, CaptureEncoderDelegate {
    public weak var listener: StreamControllerListener?

    private let controlClient = ControlClient()
    private let mediaLock = NSLock()
    private var controlEnabled = false
    private var encoder: CaptureEncoder?
    private var sender: UdpStreamSender?
    private var packetizer = RtpSwiftPacketizer()

    private var activeLadder: Ladder?
    private var targetIp: String = "127.0.0.1"
    private var targetPort: UInt16 = 5004
    public private(set) var selectedCameraPosition: CameraPosition = .back

    private var tcpFrameCounter: Int = 0
    private var tcpByteCounter: Int64 = 0
    private var tcpLastMetricsWindowStart: Date = Date()

    public private(set) var currentMetrics = StreamMetrics()

    public init() {
        controlClient.delegate = self
        controlClient.onConnectionStatus = { [weak self] status in
            guard let self = self else { return }
            DispatchQueue.main.async { self.listener?.streamControllerDidUpdateStatus(self, status: status) }
        }
    }

    public func connect(to endpoint: NWEndpoint) {
        stopControl()
        controlEnabled = true
        controlClient.connect(to: endpoint)
    }

    public func startControl() {
        controlEnabled = true
        controlClient.start()
        listener?.streamControllerDidUpdateStatus(self, status: "Control channel listening")
        updateMetrics()
    }

    public func stopControl() {
        controlEnabled = false
        controlClient.stop()
        stopStreaming()
        listener?.streamControllerDidUpdateStatus(self, status: "Control channel stopped")
        updateMetrics()
    }

    public func isStreaming() -> Bool {
        mediaLock.lock(); defer { mediaLock.unlock() }
        return encoder != nil
    }

    public func setCameraPosition(_ position: CameraPosition) {
        selectedCameraPosition = position
        if isStreaming(), let ladder = activeLadder {
            let ip = targetIp
            let port = targetPort
            stopStreaming()
            startStreaming(ladder: ladder, targetIp: ip, targetPort: port)
        }
    }

    public func selectLadder(_ ladder: Ladder) {
        if isStreaming() {
            let ip = targetIp
            let port = targetPort
            stopStreaming()
            startStreaming(ladder: ladder, targetIp: ip, targetPort: port)
        } else {
            activeLadder = ladder
            updateMetrics()
        }
    }

    // MARK: - ControlClientDelegate

    public func controlClientDidReceiveStart(_ client: ControlClient, ladder: Ladder) {
        guard controlEnabled, let (destinationIp, destinationPort) = client.destination else { return }
        startStreaming(ladder: ladder, targetIp: destinationIp, targetPort: destinationPort)
    }

    public func controlClientDidReceiveStop(_ client: ControlClient) {
        stopStreaming()
    }

    public func controlClientDidReceiveNack(_ client: ControlClient, seqs: [Int]) {
        for seq in seqs {
            sender?.retransmitPacket(seq: seq)
        }
    }

    public func controlClientDidReceivePli(_ client: ControlClient) {
        encoder?.requestKeyFrame()
    }

    public func controlClientDidChangeBitrate(_ client: ControlClient, bitrateBps: Int) {
        encoder?.setBitrate(bitrateBps)
    }

    public func controlClientDidChangeLadder(_ client: ControlClient, newLadder: Ladder) {
        let ip = targetIp
        let port = targetPort
        stopStreaming()
        startStreaming(ladder: newLadder, targetIp: ip, targetPort: port)
    }

    // MARK: - CaptureEncoderDelegate

    public func captureEncoderDidOutputAccessUnit(_ encoder: CaptureEncoder, data: Data, ptsUs: Int64, isKeyFrame: Bool) {
        mediaLock.lock()
        let current = self.encoder === encoder
        let activeSender = sender
        mediaLock.unlock()
        guard current else { return }
        if controlClient.isTcpConnected {
            let packets = packetizer.packetize(accessUnit: data, ptsUs: ptsUs)
            var totalBytes: Int64 = 0
            totalBytes = Int64(packets.reduce(0) { $0 + $1.count })
            controlClient.sendTcpMedia(packets: packets)

            tcpFrameCounter += 1
            tcpByteCounter += totalBytes

            let now = Date()
            let elapsed = now.timeIntervalSince(tcpLastMetricsWindowStart)
            if elapsed >= 1.0 {
                let liveFps = Double(tcpFrameCounter) / elapsed
                let liveMbps = (Double(tcpByteCounter) * 8.0) / (elapsed * 1_000_000.0)
                tcpFrameCounter = 0
                tcpByteCounter = 0
                tcpLastMetricsWindowStart = now
                updateMetrics(fps: liveFps, mbps: liveMbps)
            }
        } else {
            activeSender?.onAccessUnit(annexB: data, ptsUs: ptsUs, isKeyFrame: isKeyFrame)
        }
    }

    public func captureEncoderDidError(_ encoder: CaptureEncoder, message: String) {
        listener?.streamControllerDidUpdateStatus(self, status: "Encoder error: \(message)")
    }

    // MARK: - Private Methods

    private func updateMetrics(fps: Double = 0.0, mbps: Double = 0.0) {
        let mode = controlClient.isTcpConnected ? "USB TCP" : "WiFi UDP"
        let tier = activeLadder?.tierName ?? (controlClient.activeLadder?.tierName ?? "4K60")
        let status: String
        if isStreaming() {
            status = "Streaming"
        } else if controlClient.activeLadder == nil && activeLadder == nil {
            status = "Idle"
        } else {
            status = "Reconnecting"
        }

        currentMetrics = StreamMetrics(
            connectionMode: mode,
            ladderTier: tier,
            streamingStatus: status,
            liveFps: fps,
            liveBitrateMbps: mbps
        )
        listener?.streamControllerDidUpdateMetrics(self, metrics: currentMetrics)
    }

    private func startStreaming(ladder: Ladder, targetIp: String, targetPort: UInt16) {
        stopStreaming()
        self.targetIp = targetIp
        self.targetPort = targetPort
        activeLadder = ladder

        self.packetizer = RtpSwiftPacketizer(codec: ladder.codec)

        let captureEncoder = CaptureEncoder(delegate: self)
        captureEncoder.configure(
            width: ladder.width,
            height: ladder.height,
            fps: ladder.fps,
            bitrateBps: ladder.bitrateBps,
            codec: ladder.codec,
            cameraPosition: selectedCameraPosition
        )
        mediaLock.lock()
        self.encoder = captureEncoder
        mediaLock.unlock()

        tcpFrameCounter = 0
        tcpByteCounter = 0
        tcpLastMetricsWindowStart = Date()

        if !controlClient.isTcpConnected {
            let udpSender = UdpStreamSender(targetIp: targetIp, targetPort: targetPort, packetizer: packetizer, onKeyFrameNeeded: { [weak captureEncoder] in captureEncoder?.requestKeyFrame() }) { [weak self] stats in
                guard let self = self else { return }
                self.updateMetrics(fps: Double(stats.fps), mbps: stats.mbps)
                self.listener?.streamControllerDidUpdateStatus(
                    self,
                    status: "UDP \(ladder.width)x\(ladder.height)@\(ladder.fps): \(stats.fps) fps, \(String(format: "%.1f", stats.mbps)) Mbps, \(stats.packetsSent) pkts"
                )
            }
            mediaLock.lock()
            self.sender = udpSender
            mediaLock.unlock()
            udpSender.start()
        } else {
            updateMetrics(fps: Double(ladder.fps), mbps: Double(ladder.bitrateBps) / 1_000_000.0)
        }

        captureEncoder.start()
        listener?.streamControllerDidUpdateStatus(self, status: "Streaming started: \(ladder.summary)")
        updateMetrics()
    }

    private func stopStreaming() {
        mediaLock.lock()
        let oldEncoder = encoder
        let oldSender = sender
        encoder = nil
        sender = nil
        mediaLock.unlock()
        // Drain callbacks without holding the lock they use to snapshot media state.
        oldEncoder?.stop()
        oldSender?.stop()
        activeLadder = nil
        listener?.streamControllerDidUpdateStatus(self, status: "Streaming stopped")
        updateMetrics()
    }
}

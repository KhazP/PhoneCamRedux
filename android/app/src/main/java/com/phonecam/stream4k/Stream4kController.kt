package com.phonecam.stream4k

import android.content.Context
import android.media.MediaCodec
import android.util.Log
import android.view.Surface
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.nio.charset.StandardCharsets

/**
 * Orchestrates probe -> encoder -> camera -> sender for the 4K60 UDP path and
 * answers the PHONECAM4K text control protocol on UDP port 47822.
 *
 * Lifecycle-safe: [stop] is idempotent and the controller survives repeated
 * start/stop cycles. All heavy resources (camera, codec, sockets) are
 * released in [stop] / [release].
 */
open class Stream4kController(context: Context) {
    interface Listener {
        /** Human-readable state line for the UI. Called on arbitrary threads. */
        fun onStatus(message: String)
    }

    var listener: Listener? = null

    private val appContext = context.applicationContext
    @Volatile internal var probe: DeviceCapabilitiesSource = AndroidCapabilityProbe(appContext)

    @Volatile private var persistentSurface: Surface? = null
    @Volatile var encoder: HevcEncoder? = null
        internal set
    @Volatile private var camera: Camera2Pipeline? = null
    @Volatile private var sender: UdpStreamSender? = null
    @Volatile var activeLadder: Ladder? = null
        internal set
    @Volatile var negotiatedLadder: Ladder? = null
        internal set
    @Volatile var consecutiveGoodReports = 0
        internal set
    @Volatile private var controlRunning = false
    private var controlThread: Thread? = null
    private var controlSocket: DatagramSocket? = null
    @Volatile var lastPeerAddress: InetAddress? = null
        private set
    @Volatile var lastPeerPort: Int? = null
        private set
    @Volatile var currentBitrate = 0
        internal set
    @Volatile var rttMs: Double = 0.0
        internal set
    @Volatile var clockOffsetMs: Double = 0.0
        internal set
    @Volatile private var lastMessageTime = 0L
    @Volatile private var keepaliveThread: Thread? = null
    private var tcpServerSocket: java.net.ServerSocket? = null
    @Volatile private var tcpClientSocket: java.net.Socket? = null
    @Volatile private var tcpSender: TcpStreamSender? = null
    private var tcpControlThread: Thread? = null

    fun updateRttAndClockOffset(clientSendTimeMs: Long, serverRecvTimeMs: Long, serverSendTimeMs: Long, clientRecvTimeMs: Long) {
        if (clientSendTimeMs > 0 && clientRecvTimeMs >= clientSendTimeMs) {
            val rtt = (clientRecvTimeMs - clientSendTimeMs) - (serverSendTimeMs - serverRecvTimeMs)
            val offset = ((serverRecvTimeMs - clientSendTimeMs) + (serverSendTimeMs - clientRecvTimeMs)) / 2.0
            rttMs = maxOf(0.0, rtt.toDouble())
            clockOffsetMs = offset
            sender?.updateRttAndClockOffset(rttMs, clockOffsetMs)
        }
    }

    fun probeLadder(): Ladder? {
        val p = probe
        return if (p is AndroidCapabilityProbe) {
            p.probe()
        } else {
            CapabilityProbe.chooseLadder(p.supportedCombos(), p.hasHevcEncoder(), p.normalSessionCombos())
        }
    }

    fun probeLadders(): List<Ladder> {
        val p = probe
        return if (p is AndroidCapabilityProbe) {
            val top = p.probe()
            if (top == null) emptyList()
            else CapabilityProbe.supportedLadders(p.supportedCombos(), p.hasHevcEncoder(), p.normalSessionCombos())
        } else {
            CapabilityProbe.supportedLadders(p.supportedCombos(), p.hasHevcEncoder(), p.normalSessionCombos())
        }
    }

    fun capabilityReport(): String {
        val p = probe
        return if (p is AndroidCapabilityProbe) {
            p.report()
        } else {
            "Fake Capabilities"
        }
    }

    @Synchronized
    open fun start(ladder: Ladder, targetIp: String, targetPort: Int): Boolean {
        stopStreaming()
        return try {
            val surface = MediaCodec.createPersistentInputSurface()
            val hevcEncoder = HevcEncoder()
            val activeTcpSender = tcpSender
            val udpSender = if (activeTcpSender == null) {
                UdpStreamSender(
                    targetIp = targetIp,
                    targetPort = targetPort,
                    onStats = { stats ->
                        listener?.onStatus(
                            "4K UDP ${ladder.width}x${ladder.height}@${ladder.fps}: " +
                                "${stats.fps} fps, ${String.format(java.util.Locale.US, "%.1f", stats.mbps)} Mbps, " +
                                "${stats.packetsSent} pkts, ${stats.droppedFrames} dropped"
                        )
                    }
                )
            } else null

            hevcEncoder.callback = object : HevcEncoder.Callback {
                private val packetizer = RtpHevcPacketizer()

                override fun onAccessUnit(annexB: ByteArray, ptsUs: Long, isKeyFrame: Boolean) {
                    if (activeTcpSender != null) {
                        val packets = packetizer.packetize(annexB, ptsUs)
                        for (packet in packets) {
                            activeTcpSender.sendFrame(2.toByte(), packet)
                        }
                    } else {
                        udpSender?.onAccessUnit(annexB, ptsUs, isKeyFrame)
                    }
                }

                override fun onError(message: String) {
                    Log.e(TAG, message)
                    listener?.onStatus("4K encoder error: $message")
                }
            }
            hevcEncoder.configure(
                width = ladder.width,
                height = ladder.height,
                bitrateBps = ladder.bitrateBps,
                fps = ladder.fps,
                persistentInputSurface = surface
            )
            val cameraPipeline = Camera2Pipeline(appContext)
            cameraPipeline.stateCallback = object : Camera2Pipeline.StateCallback {
                override fun onStreamingStarted() {
                    listener?.onStatus("4K camera streaming: ${ladder.summary}")
                }

                override fun onStreamingStopped() {
                    listener?.onStatus("4K camera stopped")
                }

                override fun onError(message: String) {
                    listener?.onStatus("4K camera error: $message")
                }
            }

            persistentSurface = surface
            encoder = hevcEncoder
            sender = udpSender
            camera = cameraPipeline
            activeLadder = ladder
            currentBitrate = ladder.bitrateBps
            consecutiveGoodReports = 0
            lastMessageTime = System.currentTimeMillis()

            udpSender?.start()
            hevcEncoder.start()
            cameraPipeline.open(ladder, surface)
            startKeepaliveMonitor()
            Log.i(TAG, "4K start -> $targetIp:$targetPort ${ladder.summary} (TCP=${activeTcpSender != null})")
            true
        } catch (e: Exception) {
            Log.e(TAG, "4K start failed", e)
            listener?.onStatus("4K start failed: ${e.message}")
            stopStreaming()
            false
        }
    }

    /** Full stop: streaming resources plus the control listener. */
    @Synchronized
    fun stop() {
        stopStreaming()
        stopControlListener()
    }

    /** Idempotent streaming-only stop; the control listener keeps running. */
    @Synchronized
    open fun stopStreaming() {
        stopKeepaliveMonitor()
        camera?.close()
        camera = null
        try {
            encoder?.release()
        } catch (e: Exception) {
            Log.w(TAG, "Encoder release failed", e)
        }
        encoder = null
        sender?.stop()
        sender = null
        try {
            persistentSurface?.release()
        } catch (e: Exception) {
            Log.w(TAG, "Persistent surface release failed", e)
        }
        persistentSurface = null
        activeLadder = null
        consecutiveGoodReports = 0
    }

    fun isStreaming(): Boolean = encoder != null

    fun isLoopbackClient(): Boolean {
        return lastPeerAddress?.isLoopbackAddress == true
    }

    fun isTcpActive(): Boolean {
        return tcpClientSocket != null && tcpClientSocket?.isConnected == true
    }

    @Synchronized
    private fun startKeepaliveMonitor() {
        stopKeepaliveMonitor()
        lastMessageTime = System.currentTimeMillis()
        keepaliveThread = Thread({
            while (isStreaming()) {
                try {
                    Thread.sleep(1000)
                } catch (e: InterruptedException) {
                    break
                }
                // Only enforce keepalive timeout if client control session was established via RPC
                if (lastPeerAddress != null && System.currentTimeMillis() - lastMessageTime > 10000) {
                    Log.w(TAG, "ABR/Keepalive: Timeout. No control messages received from peer in 10s. Stopping stream.")
                    listener?.onStatus("UDP stopped: client timeout")
                    stopStreaming()
                    break
                }
            }
        }, "PhoneCamKeepaliveMonitor").apply {
            isDaemon = true
            start()
        }
    }

    @Synchronized
    private fun stopKeepaliveMonitor() {
        keepaliveThread?.interrupt()
        keepaliveThread = null
    }

    // ------------------------------------------------------------------
    // UDP control protocol on port 47822
    // ------------------------------------------------------------------

    private var powerManager: android.os.PowerManager? = null
    private var thermalListener: android.os.PowerManager.OnThermalStatusChangedListener? = null
    private var powerSaveReceiver: android.content.BroadcastReceiver? = null

    open fun triggerThermalOrBatteryStepDown(reason: String) {
        val ladder = activeLadder ?: return
        val nextLadder = getNextLowerLadder(ladder)
        if (nextLadder != null) {
            Log.i(TAG, "Thermal/Battery guardrail ($reason): stepping down from ${ladder.summary} to ${nextLadder.summary}")
            listener?.onStatus("Guardrail ($reason): stepping down to ${nextLadder.summary}")
            val ip = lastPeerAddress?.hostAddress ?: "127.0.0.1"
            val port = lastPeerPort ?: 5004
            Thread { start(nextLadder, ip, port) }.start()
        }
    }

    open fun handleThermalStatusChanged(status: Int) {
        when {
            status >= android.os.PowerManager.THERMAL_STATUS_EMERGENCY -> {
                Log.e(TAG, "Thermal emergency ($status): stopping streaming to protect device")
                listener?.onStatus("Thermal EMERGENCY ($status): stopping stream")
                stopStreaming()
            }
            status >= android.os.PowerManager.THERMAL_STATUS_SEVERE -> {
                val ladder = activeLadder
                if (ladder != null) {
                    val lowestLadder = getLowestAvailableLadder() ?: getNextLowerLadder(ladder)
                    if (lowestLadder != null && lowestLadder != ladder) {
                        Log.w(TAG, "Thermal severe/critical ($status): stepping down to lowest ${lowestLadder.summary}")
                        listener?.onStatus("Thermal SEVERE ($status): stepping down to ${lowestLadder.summary}")
                        val ip = lastPeerAddress?.hostAddress ?: "127.0.0.1"
                        val port = lastPeerPort ?: 5004
                        Thread { start(lowestLadder, ip, port) }.start()
                    } else {
                        currentBitrate = (currentBitrate * 0.5).toInt().coerceAtLeast(1_000_000)
                        encoder?.setBitrate(currentBitrate)
                        sender?.setBitrate(currentBitrate)
                    }
                }
            }
            status >= android.os.PowerManager.THERMAL_STATUS_MODERATE -> {
                triggerThermalOrBatteryStepDown("Thermal status MODERATE ($status)")
            }
        }
    }

    internal fun getLowestAvailableLadder(): Ladder? {
        val combos = try { probe.supportedCombos() } catch (e: Exception) { emptySet() }
        val normalSession = try { probe.normalSessionCombos() } catch (e: Exception) { combos }
        val allLadders = CapabilityProbe.supportedLadders(combos, probe.hasHevcEncoder(), normalSession)
        return allLadders.lastOrNull()
    }

    private fun setupGuardrails() {
        powerManager = appContext.getSystemService(Context.POWER_SERVICE) as? android.os.PowerManager
        if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.Q) {
            val listener = android.os.PowerManager.OnThermalStatusChangedListener { status ->
                handleThermalStatusChanged(status)
            }
            try {
                powerManager?.addThermalStatusListener(listener)
                thermalListener = listener
            } catch (e: Exception) {
                Log.w(TAG, "Failed to register thermal listener: ${e.message}")
            }
        }
        val receiver = object : android.content.BroadcastReceiver() {
            override fun onReceive(context: Context, intent: android.content.Intent) {
                if (android.os.PowerManager.ACTION_POWER_SAVE_MODE_CHANGED == intent.action) {
                    if (powerManager?.isPowerSaveMode == true) {
                        triggerThermalOrBatteryStepDown("Power Save Mode Enabled")
                    }
                }
            }
        }
        try {
            appContext.registerReceiver(receiver, android.content.IntentFilter(android.os.PowerManager.ACTION_POWER_SAVE_MODE_CHANGED))
            powerSaveReceiver = receiver
        } catch (e: Exception) {
            Log.w(TAG, "Failed to register power save receiver: ${e.message}")
        }
    }

    private fun teardownGuardrails() {
        if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.Q) {
            thermalListener?.let {
                try { powerManager?.removeThermalStatusListener(it) } catch (_: Exception) {}
            }
            thermalListener = null
        }
        powerSaveReceiver?.let {
            try { appContext.unregisterReceiver(it) } catch (_: Exception) {}
        }
        powerSaveReceiver = null
    }

    @Synchronized
    fun startControlListener() {
        if (controlRunning) return
        controlRunning = true
        setupGuardrails()
        controlThread = Thread({ controlLoop() }, "PhoneCam4kControl").apply {
            isDaemon = true
            start()
        }
        tcpControlThread = Thread({ tcpControlLoop() }, "PhoneCam4kTcpControl").apply {
            isDaemon = true
            start()
        }
    }

    @Synchronized
    fun stopControlListener() {
        controlRunning = false
        teardownGuardrails()
        try {
            controlSocket?.close()
        } catch (e: Exception) {
            Log.w(TAG, "Control socket close failed", e)
        }
        controlSocket = null
        try {
            tcpServerSocket?.close()
        } catch (e: Exception) {
            Log.w(TAG, "TCP ServerSocket close failed", e)
        }
        tcpServerSocket = null
        try {
            tcpClientSocket?.close()
        } catch (e: Exception) {
            Log.w(TAG, "TCP client socket close failed", e)
        }
        tcpClientSocket = null
        tcpSender?.stop()
        tcpSender = null
        controlThread?.join(500)
        controlThread = null
        tcpControlThread?.join(500)
        tcpControlThread = null
    }

    private fun tcpControlLoop() {
        val serverSocket = try {
            java.net.ServerSocket().apply {
                reuseAddress = true
                bind(java.net.InetSocketAddress(CONTROL_PORT))
            }
        } catch (e: Exception) {
            Log.e(TAG, "TCP control listener bind failed on $CONTROL_PORT", e)
            return
        }
        tcpServerSocket = serverSocket
        while (controlRunning) {
            val client = try {
                serverSocket.accept()
            } catch (e: java.io.IOException) {
                break
            }
            tcpClientSocket = client
            try {
                client.soTimeout = 2000
                val input = java.io.DataInputStream(client.getInputStream())
                val outSender = TcpStreamSender(client) { stats ->
                    listener?.onStatus(
                        "4K TCP ${activeLadder?.width}x${activeLadder?.height}: " +
                            "${stats.fps} fps, ${String.format(java.util.Locale.US, "%.1f", stats.mbps)} Mbps, " +
                            "${stats.packetsSent} pkts"
                    )
                }
                tcpSender = outSender
                outSender.start()
                
                lastPeerAddress = client.inetAddress
                lastPeerPort = client.port
                
                while (controlRunning) {
                    val channel = input.readByte()
                    input.readByte() // reserved byte
                    val length = input.readInt()
                    val payload = ByteArray(length)
                    input.readFully(payload)
                    
                    if (channel == 1.toByte()) {
                        val text = String(payload, StandardCharsets.UTF_8).trim()
                        val reply = handleControlCommand(text, client.inetAddress, client.port)
                        if (reply != null) {
                            val replyBytes = reply.toByteArray(StandardCharsets.UTF_8)
                            outSender.sendFrame(1.toByte(), replyBytes)
                        }
                    }
                }
            } catch (e: Exception) {
                if (controlRunning) Log.w(TAG, "TCP client error: ${e.message}")
            } finally {
                tcpSender?.stop()
                tcpSender = null
                try { client.close() } catch (e: Exception) {}
                tcpClientSocket = null
            }
        }
    }

    private fun controlLoop() {
        val socket = try {
            DatagramSocket(null).apply {
                reuseAddress = true
                bind(java.net.InetSocketAddress(CONTROL_PORT))
            }
        } catch (e: Exception) {
            Log.e(TAG, "Control listener bind failed on $CONTROL_PORT", e)
            controlRunning = false
            return
        }
        controlSocket = socket
        val buffer = ByteArray(1024)
        while (controlRunning) {
            val packet = DatagramPacket(buffer, buffer.size)
            try {
                socket.receive(packet)
            } catch (e: Exception) {
                if (controlRunning) Log.w(TAG, "Control receive failed", e)
                break
            }
            lastPeerAddress = packet.address

            // Check for 32-byte binary feedback packet ('F', 'B', ver 1, type 1)
            if (packet.length == 32 && buffer[0] == 'F'.code.toByte() && buffer[1] == 'B'.code.toByte() && buffer[2] == 1.toByte() && buffer[3] == 1.toByte()) {
                val crc = java.util.zip.CRC32()
                crc.update(buffer, 0, 28)
                val calculatedCrc = crc.value and 0xFFFFFFFFL
                val packetCrc = ((buffer[28].toLong() and 0xFF) shl 24) or
                                ((buffer[29].toLong() and 0xFF) shl 16) or
                                ((buffer[30].toLong() and 0xFF) shl 8) or
                                (buffer[31].toLong() and 0xFF)
                if (calculatedCrc == packetCrc) {
                    lastMessageTime = System.currentTimeMillis()
                    val lossRaw = ((buffer[8].toInt() and 0xFF) shl 8) or (buffer[9].toInt() and 0xFF)
                    val lossFraction = lossRaw / 65535.0
                    val nackCount = ((buffer[10].toInt() and 0xFF) shl 8) or (buffer[11].toInt() and 0xFF)
                    val jitterRaw = ((buffer[12].toLong() and 0xFF) shl 24) or ((buffer[13].toLong() and 0xFF) shl 16) or ((buffer[14].toLong() and 0xFF) shl 8) or (buffer[15].toLong() and 0xFF)
                    val jitterMs = jitterRaw / 65536.0
                    val rttRaw = ((buffer[16].toLong() and 0xFF) shl 24) or ((buffer[17].toLong() and 0xFF) shl 16) or ((buffer[18].toLong() and 0xFF) shl 8) or (buffer[19].toLong() and 0xFF)
                    val rttMs = rttRaw / 65536.0
                    val arrivalDeltaRaw = ((buffer[20].toInt() and 0xFF) shl 24) or ((buffer[21].toInt() and 0xFF) shl 16) or ((buffer[22].toInt() and 0xFF) shl 8) or (buffer[23].toInt() and 0xFF)
                    val arrivalDeltaMs = arrivalDeltaRaw / 65536.0
                    handleBitrateAdaptation(lossFraction, jitterMs, nackCount.toDouble(), rttMs, arrivalDeltaMs)
                    continue
                }
            }

            val text = String(packet.data, packet.offset, packet.length, StandardCharsets.UTF_8).trim()
            val reply = handleControlCommand(text, packet.address, packet.port)
            if (reply != null) {
                try {
                    val payload = reply.toByteArray(StandardCharsets.UTF_8)
                    socket.send(DatagramPacket(payload, payload.size, packet.address, packet.port))
                } catch (e: Exception) {
                    Log.w(TAG, "Control reply failed", e)
                }
            }
        }
    }

    /**
     * Parses one JSON control command and applies it. Returns the JSON reply text or
     * null when no reply is due.
     */
    internal fun handleControlCommand(text: String, peerAddress: InetAddress, peerPort: Int): String? {
        val map = try {
            JsonHelper.parse(text)
        } catch (e: Exception) {
            return null
        }
        val type = map["type"] as? String ?: return null
        
        lastMessageTime = System.currentTimeMillis()
        
        return when (type) {
            "ping" -> {
                val clientTimeMs = (map["client_time_ms"] as? Number)?.toLong() ?: (map["ts"] as? Number)?.toLong() ?: 0L
                val serverTimeMs = System.currentTimeMillis()
                val ladders = probeLadders()
                val ladderJson = ladders.joinToString(separator = ",", prefix = "[", postfix = "]") { l ->
                    "{\"width\":${l.width},\"height\":${l.height},\"fps\":${l.fps},\"bitrate\":${l.bitrateBps}}"
                }
                "{\"version\":\"1.0\",\"type\":\"pong\",\"device_name\":\"Android Phone\",\"capabilities\":{\"ladder\":$ladderJson},\"state\":\"${if (isStreaming()) "streaming" else "idle"}\",\"server_time_ms\":$serverTimeMs,\"client_time_ms\":$clientTimeMs,\"rtt_ms\":$rttMs,\"clock_offset_ms\":$clockOffsetMs}"
            }
            "pong", "rtt_pong", "rtt_ping" -> {
                val clientSend = (map["client_time_ms"] as? Number)?.toLong() ?: 0L
                val serverRecv = (map["server_time_ms"] as? Number)?.toLong() ?: 0L
                val serverSend = (map["server_send_time_ms"] as? Number)?.toLong() ?: serverRecv
                if (clientSend > 0) {
                    updateRttAndClockOffset(clientSend, serverRecv, serverSend, System.currentTimeMillis())
                }
                null
            }
            "connect" -> {
                val sel = map["selected_ladder"] as? Map<*, *>
                val w = (sel?.get("width") as? Number)?.toInt() ?: (map["width"] as? Number)?.toInt() ?: 1920
                val h = (sel?.get("height") as? Number)?.toInt() ?: (map["height"] as? Number)?.toInt() ?: 1080
                val fps = (sel?.get("fps") as? Number)?.toInt() ?: (map["fps"] as? Number)?.toInt() ?: 60
                val streamPort = (map["stream_port"] as? Number)?.toInt() ?: 5004
                
                val resolved = resolveRequestedLadder(w, h, fps, 0)
                if (resolved == null) {
                    "{\"version\":\"1.0\",\"type\":\"connect_ack\",\"status\":\"error\",\"reason\":\"unsupported_ladder\"}"
                } else {
                    lastPeerAddress = peerAddress
                    lastPeerPort = streamPort
                    activeLadder = resolved
                    negotiatedLadder = resolved
                    "{\"version\":\"1.0\",\"type\":\"connect_ack\",\"status\":\"success\",\"selected_ladder\":{\"width\":${resolved.width},\"height\":${resolved.height},\"fps\":${resolved.fps},\"bitrate\":${resolved.bitrateBps}}}"
                }
            }
            "start" -> {
                val sel = map["selected_ladder"] as? Map<*, *>
                val w = (sel?.get("width") as? Number)?.toInt() ?: (map["width"] as? Number)?.toInt() ?: (map["w"] as? Number)?.toInt()
                val h = (sel?.get("height") as? Number)?.toInt() ?: (map["height"] as? Number)?.toInt() ?: (map["h"] as? Number)?.toInt()
                val fps = (sel?.get("fps") as? Number)?.toInt() ?: (map["fps"] as? Number)?.toInt()

                if (w != null && h != null && fps != null) {
                    val req = resolveRequestedLadder(w, h, fps, 0)
                    if (req != null) {
                        activeLadder = req
                        negotiatedLadder = req
                    }
                }
                val ladder = activeLadder ?: resolveRequestedLadder(1920, 1080, 60, 0) ?: probeLadder()!!
                val ip = lastPeerAddress?.hostAddress ?: peerAddress.hostAddress
                val port = lastPeerPort ?: 5004
                val ok = start(ladder, ip, port)
                if (ok) {
                    "{\"version\":\"1.0\",\"type\":\"start_ack\",\"status\":\"success\"}"
                } else {
                    "{\"version\":\"1.0\",\"type\":\"start_ack\",\"status\":\"error\"}"
                }
            }
            "stop" -> {
                stopStreaming()
                "{\"version\":\"1.0\",\"type\":\"stop_ack\",\"status\":\"success\"}"
            }
            "nack" -> {
                val seqs = map["seqs"] as? List<*>
                if (seqs != null) {
                    for (seqObj in seqs) {
                        val seq = (seqObj as? Number)?.toInt()
                        if (seq != null) {
                            sender?.retransmitPacket(seq)
                        }
                    }
                }
                null
            }
            "pli" -> {
                encoder?.requestKeyFrame()
                null
            }
            "feedback" -> {
                val lossFractionObj = map["loss_fraction"] as? Number
                val lossFraction = lossFractionObj?.toDouble() ?: 0.0
                val jitterMsObj = map["jitter_ms"] as? Number
                val jitterMs = jitterMsObj?.toDouble() ?: 0.0
                val nackRate = (map["nack_rate"] as? Number)?.toDouble() ?: (map["nack_count"] as? Number)?.toDouble() ?: 0.0
                val rttMsVal = (map["rtt_ms"] as? Number)?.toDouble() ?: 0.0
                val arrivalDeltaMs = (map["arrival_delta_ms"] as? Number)?.toDouble() ?: 0.0
                val congestionState = map["congestion_state"] as? String ?: "normal"
                if (rttMsVal > 0.0) {
                    this.rttMs = rttMsVal
                    sender?.updateRttAndClockOffset(rttMsVal, clockOffsetMs)
                }
                handleBitrateAdaptation(lossFraction, jitterMs, nackRate, rttMsVal, arrivalDeltaMs, congestionState)
                null
            }
            else -> null
        }
    }

    internal fun getTierFloor(ladder: Ladder): Int {
        return when {
            ladder.width == 3840 && ladder.fps == 60 -> 25_000_000
            ladder.width == 3840 && ladder.fps == 30 -> 15_000_000
            ladder.width == 1920 && ladder.fps == 60 -> 8_000_000
            else -> 4_000_000
        }
    }

    internal fun handleBitrateAdaptation(
        lossFraction: Double,
        jitterMs: Double,
        nackRate: Double = 0.0,
        rttMs: Double = 0.0,
        arrivalDeltaMs: Double = 0.0,
        congestionState: String = "normal"
    ) {
        val ladder = activeLadder ?: return
        val enc = encoder ?: return

        // Emergency / Outage Guard Step Down
        if (lossFraction > 0.05 || nackRate > 50.0) {
            consecutiveGoodReports = 0
            currentBitrate = (currentBitrate * 0.75).toInt()
            val minBitrate = getTierFloor(ladder)
            if (currentBitrate < minBitrate) {
                val nextLadder = getNextLowerLadder(ladder)
                if (nextLadder != null) {
                    Log.i(TAG, "ABR Emergency: loss $lossFraction, nackRate $nackRate, stepping down to ${nextLadder.summary}")
                    val ip = lastPeerAddress?.hostAddress ?: "127.0.0.1"
                    val port = lastPeerPort ?: 5004
                    Thread { start(nextLadder, ip, port) }.start()
                } else {
                    currentBitrate = minBitrate
                    enc.setBitrate(currentBitrate)
                    sender?.setBitrate(currentBitrate)
                }
            } else {
                enc.setBitrate(currentBitrate)
                sender?.setBitrate(currentBitrate)
            }
            enc.requestKeyFrame()
            return
        }

        // Moderate Loss Throttling
        if (lossFraction > 0.02) {
            consecutiveGoodReports = 0
            val minBitrate = getTierFloor(ladder)
            if (currentBitrate > minBitrate) {
                currentBitrate = (currentBitrate * 0.9).toInt().coerceAtLeast(minBitrate)
                enc.setBitrate(currentBitrate)
                sender?.setBitrate(currentBitrate)
                Log.i(TAG, "ABR: loss $lossFraction > 2%, decreasing bitrate to $currentBitrate Bps")
            } else {
                val nextLadder = getNextLowerLadder(ladder)
                if (nextLadder != null) {
                    Log.i(TAG, "ABR: loss $lossFraction at floor, stepping down ladder to ${nextLadder.summary}")
                    val ip = lastPeerAddress?.hostAddress ?: "127.0.0.1"
                    val port = lastPeerPort ?: 5004
                    Thread { start(nextLadder, ip, port) }.start()
                }
            }
            return
        }

        // Delay-Based Queue Draining
        if (arrivalDeltaMs > 15.0 || congestionState == "overuse") {
            consecutiveGoodReports = 0
            currentBitrate = (currentBitrate * 0.85).toInt().coerceAtLeast(getTierFloor(ladder))
            enc.setBitrate(currentBitrate)
            sender?.setBitrate(currentBitrate)
            Log.i(TAG, "ABR: delay/congestion overuse, draining queue to $currentBitrate Bps")
            return
        }

        // RTT / Jitter Buffer Bloat Response
        if (rttMs > 150.0 || jitterMs > 30.0) {
            consecutiveGoodReports = 0
            currentBitrate = getTierFloor(ladder)
            enc.setBitrate(currentBitrate)
            sender?.setBitrate(currentBitrate)
            return
        }

        // Step-Up Probing
        if (lossFraction < 0.005 && jitterMs < 10.0 && (rttMs <= 0.0 || rttMs < 50.0) && arrivalDeltaMs <= 2.0) {
            consecutiveGoodReports++
            if (consecutiveGoodReports >= 10) {
                consecutiveGoodReports = 0
                if (currentBitrate >= ladder.bitrateBps) {
                    val negotiated = negotiatedLadder
                    if (negotiated != null && isLadderLowerThan(ladder, negotiated)) {
                        val nextLadder = getNextHigherLadder(ladder)
                        if (nextLadder != null && !isLadderLowerThan(negotiated, nextLadder)) {
                            Log.i(TAG, "ABR: 10 consecutive good reports, stepping up ladder to ${nextLadder.summary}")
                            val ip = lastPeerAddress?.hostAddress ?: "127.0.0.1"
                            val port = lastPeerPort ?: 5004
                            Thread { start(nextLadder, ip, port) }.start()
                        }
                    }
                } else {
                    currentBitrate = (currentBitrate * 1.10).toInt().coerceAtMost(ladder.bitrateBps)
                    enc.setBitrate(currentBitrate)
                    sender?.setBitrate(currentBitrate)
                    Log.i(TAG, "ABR: 10 consecutive good reports, increasing bitrate to $currentBitrate Bps")
                }
            }
        } else {
            consecutiveGoodReports = 0
        }
    }

    internal fun getNextLowerLadder(current: Ladder): Ladder? {
        val combos = try { probe.supportedCombos() } catch (e: Exception) { emptySet() }
        val normalSession = try { probe.normalSessionCombos() } catch (e: Exception) { combos }
        
        if (current.width == 3840 && current.height == 2160 && current.fps == 60) {
            val c4k30 = Triple(3840, 2160, 30)
            if (c4k30 in combos) {
                return Ladder(3840, 2160, 30, c4k30 !in normalSession, 20_000_000, "4K30 HEVC fallback")
            }
            val c1080p60 = Triple(1920, 1080, 60)
            if (c1080p60 in combos) {
                return Ladder(1920, 1080, 60, c1080p60 !in normalSession, 12_000_000, "1080p60 HEVC fallback")
            }
            val c1080p30 = Triple(1920, 1080, 30)
            if (c1080p30 in combos) {
                return Ladder(1920, 1080, 30, c1080p30 !in normalSession, 6_000_000, "1080p30 HEVC fallback")
            }
        } else if (current.width == 3840 && current.height == 2160 && current.fps == 30) {
            val c1080p60 = Triple(1920, 1080, 60)
            if (c1080p60 in combos) {
                return Ladder(1920, 1080, 60, c1080p60 !in normalSession, 12_000_000, "1080p60 HEVC fallback")
            }
            val c1080p30 = Triple(1920, 1080, 30)
            if (c1080p30 in combos) {
                return Ladder(1920, 1080, 30, c1080p30 !in normalSession, 6_000_000, "1080p30 HEVC fallback")
            }
        } else if (current.width == 1920 && current.height == 1080 && current.fps == 60) {
            val c1080p30 = Triple(1920, 1080, 30)
            if (c1080p30 in combos) {
                return Ladder(1920, 1080, 30, c1080p30 !in normalSession, 6_000_000, "1080p30 HEVC fallback")
            }
        }
        return null
    }

    internal fun getNextHigherLadder(current: Ladder): Ladder? {
        val combos = try { probe.supportedCombos() } catch (e: Exception) { emptySet() }
        val normalSession = try { probe.normalSessionCombos() } catch (e: Exception) { combos }
        
        if (current.width == 1920 && current.height == 1080 && current.fps == 30) {
            val c1080p60 = Triple(1920, 1080, 60)
            if (c1080p60 in combos) {
                return Ladder(1920, 1080, 60, c1080p60 !in normalSession, 12_000_000, "1080p60 HEVC fallback")
            }
            val c4k30 = Triple(3840, 2160, 30)
            if (c4k30 in combos) {
                return Ladder(3840, 2160, 30, c4k30 !in normalSession, 20_000_000, "4K30 HEVC fallback")
            }
            val c4k60 = Triple(3840, 2160, 60)
            if (c4k60 in combos) {
                return Ladder(3840, 2160, 60, c4k60 !in normalSession, 35_000_000, "4K60 HEVC")
            }
        } else if (current.width == 1920 && current.height == 1080 && current.fps == 60) {
            val c4k30 = Triple(3840, 2160, 30)
            if (c4k30 in combos) {
                return Ladder(3840, 2160, 30, c4k30 !in normalSession, 20_000_000, "4K30 HEVC fallback")
            }
            val c4k60 = Triple(3840, 2160, 60)
            if (c4k60 in combos) {
                return Ladder(3840, 2160, 60, c4k60 !in normalSession, 35_000_000, "4K60 HEVC")
            }
        } else if (current.width == 3840 && current.height == 2160 && current.fps == 30) {
            val c4k60 = Triple(3840, 2160, 60)
            if (c4k60 in combos) {
                return Ladder(3840, 2160, 60, c4k60 !in normalSession, 35_000_000, "4K60 HEVC")
            }
        }
        return null
    }

    internal fun isLadderLowerThan(a: Ladder, b: Ladder): Boolean {
        if (a.width < b.width) return true
        if (a.width == b.width && a.height < b.height) return true
        if (a.width == b.width && a.height == b.height && a.fps < b.fps) return true
        return false
    }

    fun resolveRequestedLadder(width: Int, height: Int, fps: Int, bitrateBps: Int): Ladder? {
        val combos = try {
            probe.supportedCombos()
        } catch (e: Exception) {
            emptySet()
        }
        val normalCombos = try {
            probe.normalSessionCombos()
        } catch (e: Exception) {
            combos
        }

        // Exact match check
        if (Triple(width, height, fps) in combos || Triple(width, height, fps) in normalCombos) {
            val needsHighSpeed = Triple(width, height, fps) !in normalCombos
            val bitrate = if (bitrateBps > 0) bitrateBps else when {
                width == 3840 && fps == 60 -> 35_000_000
                width == 3840 && fps == 30 -> 20_000_000
                width == 1920 && fps == 60 -> 12_000_000
                width == 1920 && fps == 30 -> 6_000_000
                else -> 4_000_000
            }
            return Ladder(
                width = width,
                height = height,
                fps = fps,
                needsHighSpeedSession = needsHighSpeed,
                bitrateBps = bitrate,
                reason = "Requested ${width}x$height@$fps"
            )
        }

        // Find candidate ladder from supported combos
        val candidate = CapabilityProbe.CANDIDATES.find {
            it.width == width && it.height == height && it.fps == fps
        } ?: CapabilityProbe.CANDIDATES.find {
            it.width <= width && it.height <= height && it.fps <= fps
        }

        if (candidate != null) {
            val needsHighSpeed = Triple(candidate.width, candidate.height, candidate.fps) !in normalCombos
            return candidate.copy(
                needsHighSpeedSession = needsHighSpeed,
                reason = "Resolved ${candidate.width}x${candidate.height}@${candidate.fps}"
            )
        }

        return probeLadder()
    }

    companion object {
        private const val TAG = "Stream4kController"
        const val CONTROL_PORT = 47822
        const val CONTROL_MAGIC = "PHONECAM4K"
        const val DEFAULT_STREAM_PORT = 5004
        private const val DEFAULT_FALLBACK_BITRATE = 12_000_000
    }
}

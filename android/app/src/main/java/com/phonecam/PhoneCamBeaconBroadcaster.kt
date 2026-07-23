package com.phonecam

import android.os.Build
import android.util.Log
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.nio.charset.StandardCharsets

class PhoneCamBeaconBroadcaster(
    private val deviceId: String,
    private val getPairingCode: () -> String,
    private val getStreamProfile: () -> StreamProfile,
    private val getIsStreaming: () -> Boolean,
    private val getLocalIp: () -> String = { "127.0.0.1" }
) {
    @Volatile private var running = false
    private var broadcasterThread: Thread? = null

    fun start() {
        if (running) return
        running = true
        broadcasterThread = Thread({ broadcastLoop() }, "PhoneCamBeaconBroadcaster").apply {
            isDaemon = true
            start()
        }
    }

    fun stop() {
        running = false
        broadcasterThread?.interrupt()
        broadcasterThread = null
    }

    fun isRunning(): Boolean = running

    private fun broadcastLoop() {
        try {
            DatagramSocket().use { socket ->
                socket.broadcast = true
                val groupAddr = try { InetAddress.getByName(MULTICAST_GROUP) } catch (_: Exception) { null }
                val globalBroadcast = try { InetAddress.getByName("255.255.255.255") } catch (_: Exception) { null }

                while (running) {
                    val profile = getStreamProfile()
                    val pairCode = getPairingCode()
                    val state = if (getIsStreaming()) "streaming" else "idle"
                    val localIp = getLocalIp()

                    val jsonPayload = buildBeaconJson(
                        deviceId = deviceId,
                        deviceName = "${Build.MANUFACTURER} ${Build.MODEL}".trim(),
                        localIp = localIp,
                        pairCode = pairCode,
                        state = state,
                        width = profile.width,
                        height = profile.height,
                        fps = profile.fps,
                        timestampMs = System.currentTimeMillis()
                    )

                    val bytes = jsonPayload.toByteArray(StandardCharsets.UTF_8)

                    if (groupAddr != null) {
                        try {
                            val packetMcast = DatagramPacket(bytes, bytes.size, groupAddr, PORT)
                            socket.send(packetMcast)
                        } catch (_: Exception) {}
                    }

                    if (globalBroadcast != null) {
                        try {
                            val packetBcast = DatagramPacket(bytes, bytes.size, globalBroadcast, PORT)
                            socket.send(packetBcast)
                        } catch (_: Exception) {}
                    }

                    try {
                        Thread.sleep(1000)
                    } catch (e: InterruptedException) {
                        break
                    }
                }
            }
        } catch (e: Exception) {
            Log.w(TAG, "Beacon thread exit: ${e.message}")
        }
    }

    companion object {
        const val PORT = 47823
        const val MULTICAST_GROUP = "239.255.47.82"
        private const val TAG = "PhoneCamBeacon"

        fun buildBeaconJson(
            deviceId: String,
            deviceName: String,
            localIp: String,
            pairCode: String,
            state: String,
            width: Int,
            height: Int,
            fps: Int,
            timestampMs: Long
        ): String {
            val safeName = deviceName.ifBlank { "Android Phone" }
            return """
            {
              "magic": "PHONECAM_BEACON",
              "version": 2,
              "device_id": "$deviceId",
              "device_name": "$safeName",
              "platform": "android",
              "ip": "$localIp",
              "control_port": 47822,
              "media_port": 5004,
              "rtsp_url": "rtsp://$localIp:8554/",
              "pair_code": "$pairCode",
              "state": "$state",
              "active_resolution": {
                "width": $width,
                "height": $height,
                "fps": $fps
              },
              "timestamp_ms": $timestampMs
            }
            """.trimIndent()
        }
    }
}

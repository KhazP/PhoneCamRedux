package com.phonecam.stream4k

import android.util.Log
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.util.concurrent.ArrayBlockingQueue
import java.util.concurrent.atomic.AtomicLong
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Sends RTP-packetized HEVC access units to a fixed (ip, port) over UDP.
 *
 * Access units arrive on the encoder drain thread via [onAccessUnit] and are
 * handed to a sender thread through a bounded queue. When the queue is full
 * the oldest access unit is dropped (counted) — the encoder never blocks.
 *
 * Includes leaky/token-bucket packet pacing to prevent micro-burst drops over UDP,
 * configurable MTU (default 1,200 bytes), and RTT/clock offset latency tracking.
 */
class UdpStreamSender(
    private val targetIp: String,
    private val targetPort: Int,
    mtu: Int = DEFAULT_MTU,
    private val packetizer: RtpHevcPacketizer = RtpHevcPacketizer(mtu = mtu),
    private val onKeyFrameNeeded: (() -> Unit)? = null,
    private val onStats: ((Stats) -> Unit)? = null
) {
    data class Stats(
        val framesSent: Long,
        val packetsSent: Long,
        val bytesSent: Long,
        val droppedFrames: Long,
        val fps: Int,
        val mbps: Double,
        val rttMs: Double = 0.0,
        val clockOffsetMs: Double = 0.0
    )

    private data class QueuedAccessUnit(val annexB: ByteArray, val ptsUs: Long)

    private val queue = ArrayBlockingQueue<QueuedAccessUnit>(QUEUE_CAPACITY_AUS)
    private val awaitingKeyFrame = AtomicBoolean(false)
    private val framesSent = AtomicLong()
    private val packetsSent = AtomicLong()
    private val bytesSent = AtomicLong()
    private val droppedFrames = AtomicLong()
    @Volatile private var running = false
    private var socket: DatagramSocket? = null
    private var senderThread: Thread? = null

    @Volatile var pacingBitrateBps: Long = 35_000_000L
    @Volatile var pacingEnabled: Boolean = true
    @Volatile var rttMs: Double = 0.0
        private set
    @Volatile var clockOffsetMs: Double = 0.0
        private set

    fun setBitrate(bitrateBps: Int) {
        if (bitrateBps > 0) {
            pacingBitrateBps = bitrateBps.toLong()
        }
    }

    fun updateRttAndClockOffset(rtt: Double, offset: Double) {
        rttMs = maxOf(0.0, rtt)
        clockOffsetMs = offset
    }

    @Synchronized
    fun start() {
        if (running) return
        running = true
        queue.clear()
        framesSent.set(0)
        packetsSent.set(0)
        bytesSent.set(0)
        droppedFrames.set(0)
        senderThread = Thread({ sendLoop() }, "PhoneCam4kSender").apply {
            isDaemon = true
            start()
        }
    }

    /** Called on the encoder thread. Never blocks: drops the oldest AU when full. */
    @Suppress("UNUSED_PARAMETER")
    fun onAccessUnit(annexB: ByteArray, ptsUs: Long, isKeyFrame: Boolean) {
        if (!running) return
        if (annexB.size > 8 * 1024 * 1024) {
            droppedFrames.incrementAndGet()
            if (!awaitingKeyFrame.getAndSet(true)) onKeyFrameNeeded?.invoke()
            return
        }
        if (awaitingKeyFrame.get() && !isKeyFrame) { droppedFrames.incrementAndGet(); return }
        if (isKeyFrame) awaitingKeyFrame.set(false)
        // Key frames are preceded by parameter sets; keep them as-is, the
        // packetizer drops AUD and passes VPS/SPS/PPS through.
        if (!queue.offer(QueuedAccessUnit(annexB, ptsUs))) {
            droppedFrames.addAndGet(queue.size.toLong() + 1)
            queue.clear()
            awaitingKeyFrame.set(true)
            onKeyFrameNeeded?.invoke()
        }
    }

    /** Retransmits a stored packet. Thread-safe, called from control thread. */
    fun retransmitPacket(seq: Int) {
        val packet = packetizer.getPacket(seq) ?: return
        val address = try {
            InetAddress.getByName(targetIp)
        } catch (e: Exception) {
            return
        }
        val datagramSocket = socket ?: return
        try {
            datagramSocket.send(DatagramPacket(packet, packet.size, address, targetPort))
        } catch (e: Exception) {
            Log.w(TAG, "NACK retransmit failed for seq $seq", e)
        }
    }

    @Synchronized
    fun stop() {
        running = false
        try {
            socket?.close()
        } catch (e: Exception) {
            Log.w(TAG, "Socket close failed", e)
        }
        senderThread?.interrupt()
        senderThread?.takeIf { it !== Thread.currentThread() }?.join()
        senderThread = null
        socket = null
        queue.clear()
    }

    private fun sendLoop() {
        val address = try {
            InetAddress.getByName(targetIp)
        } catch (e: Exception) {
            Log.e(TAG, "Bad target address $targetIp", e)
            running = false
            return
        }
        val datagramSocket = try {
            DatagramSocket().apply {
                sendBufferSize = 4 * 1024 * 1024
            }
        } catch (e: Exception) {
            Log.e(TAG, "Socket create failed", e)
            running = false
            return
        }
        socket = datagramSocket
        if (!running) { datagramSocket.close(); return }

        var windowStartMs = System.currentTimeMillis()
        var windowFrames = 0L
        var windowBytes = 0L

        var tokens = MAX_BURST_BYTES.toDouble()
        var lastTokenRefillNs = System.nanoTime()

        while (running) {
            val unit = try {
                queue.poll(100, java.util.concurrent.TimeUnit.MILLISECONDS)
            } catch (e: InterruptedException) {
                null
            } ?: continue

            val packets = try {
                packetizer.packetize(unit.annexB, unit.ptsUs)
            } catch (e: Exception) {
                Log.w(TAG, "Packetize failed", e)
                continue
            }
            for (packet in packets) {
                if (pacingEnabled) {
                    val nowNs = System.nanoTime()
                    val elapsedSec = maxOf(0L, nowNs - lastTokenRefillNs) / 1_000_000_000.0
                    lastTokenRefillNs = nowNs

                    // Refill tokens: paced at 1.25x target bitrate for burst tolerance
                    val bytesPerSec = maxOf(1_000_000.0, pacingBitrateBps * 1.25 / 8.0)
                    tokens = minOf(MAX_BURST_BYTES.toDouble(), tokens + elapsedSec * bytesPerSec)

                    val neededBytes = packet.size.toDouble()
                    if (tokens < neededBytes) {
                        val deficitBytes = neededBytes - tokens
                        val waitSec = deficitBytes / bytesPerSec
                        val waitNs = (waitSec * 1_000_000_000L).toLong()
                        if (waitNs > 0) {
                            val sleepMs = waitNs / 1_000_000L
                            val sleepNanos = (waitNs % 1_000_000L).toInt()
                            try {
                                Thread.sleep(sleepMs, sleepNanos)
                            } catch (e: InterruptedException) {
                                break
                            }
                        }
                        lastTokenRefillNs = System.nanoTime()
                        tokens = 0.0
                    } else {
                        tokens -= neededBytes
                    }
                }

                if (!running) break;
                try {
                    datagramSocket.send(DatagramPacket(packet, packet.size, address, targetPort))
                    packetsSent.incrementAndGet()
                    bytesSent.addAndGet(packet.size.toLong())
                    windowBytes += packet.size
                } catch (e: Exception) {
                    if (running) Log.w(TAG, "UDP send failed", e)
                }
            }
            if (packets.isNotEmpty()) {
                framesSent.incrementAndGet()
                windowFrames++
            }

            val nowMs = System.currentTimeMillis()
            val elapsedMs = nowMs - windowStartMs
            if (elapsedMs >= 1_000) {
                val stats = Stats(
                    framesSent = framesSent.get(),
                    packetsSent = packetsSent.get(),
                    bytesSent = bytesSent.get(),
                    droppedFrames = droppedFrames.get(),
                    fps = (windowFrames * 1_000 / elapsedMs).toInt(),
                    mbps = windowBytes * 8.0 * 1_000 / (elapsedMs * 1_000_000.0),
                    rttMs = rttMs,
                    clockOffsetMs = clockOffsetMs
                )
                windowStartMs = nowMs
                windowFrames = 0
                windowBytes = 0
                try {
                    onStats?.invoke(stats)
                } catch (e: Exception) {
                    Log.w(TAG, "Stats callback failed", e)
                }
            }
        }
    }

    companion object {
        private const val TAG = "UdpStreamSender"
        private const val QUEUE_CAPACITY_AUS = 8
        private const val DEFAULT_MTU = 1200
        private const val MAX_BURST_BYTES = 64_000
    }
}

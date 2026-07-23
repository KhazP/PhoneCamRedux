package com.phonecam.stream4k

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class UdpStreamSenderTest {

    @Test
    fun testUdpStreamSenderDefaultMtuAndPacing() {
        val sender = UdpStreamSender(
            targetIp = "127.0.0.1",
            targetPort = 5004
        )

        assertEquals(35_000_000L, sender.pacingBitrateBps)
        assertTrue(sender.pacingEnabled)

        sender.setBitrate(20_000_000)
        assertEquals(20_000_000L, sender.pacingBitrateBps)
    }

    @Test
    fun testRttAndClockOffsetUpdate() {
        val sender = UdpStreamSender(
            targetIp = "127.0.0.1",
            targetPort = 5004
        )

        assertEquals(0.0, sender.rttMs, 0.001)
        assertEquals(0.0, sender.clockOffsetMs, 0.001)

        sender.updateRttAndClockOffset(15.5, 4.2)
        assertEquals(15.5, sender.rttMs, 0.001)
        assertEquals(4.2, sender.clockOffsetMs, 0.001)
    }
}

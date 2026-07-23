package com.phonecam.stream4k

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.net.InetAddress

class ThermalGuardrailTest {

    private class FakeContext : android.content.ContextWrapper(null) {
        override fun getApplicationContext(): android.content.Context = this
        override fun getSystemService(name: String): Any? = null
        override fun getSystemServiceName(serviceClass: Class<*>): String? = null
    }

    private class TestController(context: android.content.Context) : Stream4kController(context) {
        var stepDownCount = 0
        var lastStepDownReason: String? = null
        var stopped = false

        override fun triggerThermalOrBatteryStepDown(reason: String) {
            stepDownCount++
            lastStepDownReason = reason
        }

        override fun stopStreaming() {
            stopped = true
            super.stopStreaming()
        }
    }

    private class FakeCapabilitiesSource(
        private val supported: Set<Triple<Int, Int, Int>>
    ) : DeviceCapabilitiesSource {
        override fun supportedCombos(): Set<Triple<Int, Int, Int>> = supported
        override fun normalSessionCombos(): Set<Triple<Int, Int, Int>> = supported
        override fun hasHevcEncoder(): Boolean = true
        override fun hevcEncoderSupports(width: Int, height: Int, fps: Int): Boolean = true
        override fun encoderNames(): List<String> = listOf("OMX.google.hevc.encoder")
    }

    @Test
    fun testThermalModerateTriggersStepDown() {
        val controller = TestController(FakeContext())
        val ladder = Ladder(3840, 2160, 60, false, 35_000_000, "4K60")
        controller.activeLadder = ladder

        // THERMAL_STATUS_MODERATE = 2
        controller.handleThermalStatusChanged(2)

        assertEquals(1, controller.stepDownCount)
        assertTrue(controller.lastStepDownReason?.contains("MODERATE") == true)
        assertFalse(controller.stopped)
    }

    @Test
    fun testThermalEmergencyStopsStreaming() {
        val controller = TestController(FakeContext())
        val ladder = Ladder(1920, 1080, 60, false, 12_000_000, "1080p60")
        controller.activeLadder = ladder

        // THERMAL_STATUS_EMERGENCY = 5
        controller.handleThermalStatusChanged(5)

        assertTrue(controller.stopped)
    }

    @Test
    fun testGetLowestAvailableLadder() {
        val controller = TestController(FakeContext())
        controller.probe = FakeCapabilitiesSource(
            supported = setOf(
                Triple(1920, 1080, 30),
                Triple(1920, 1080, 60),
                Triple(3840, 2160, 60)
            )
        )

        val lowest = controller.getLowestAvailableLadder()
        assertTrue(lowest != null)
        assertEquals(1920, lowest!!.width)
        assertEquals(30, lowest.fps)
    }
}

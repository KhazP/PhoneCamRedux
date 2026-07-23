package com.phonecam

import org.junit.Assert.assertEquals
import org.junit.Test

class UsbConnectionMonitorTest {
    @Test
    fun classifyTransportDisconnectedWhenNotConnected() {
        val transport = UsbConnectionMonitor.classifyTransport(
            isClientConnected = false,
            isLoopbackPeer = false,
            isUsbConnected = true,
            isAdbActive = true,
            isUdpMode = true
        )
        assertEquals(ConnectionTransportType.DISCONNECTED, transport)
    }

    @Test
    fun classifyTransportUsbWhenLoopbackPeer() {
        val transport = UsbConnectionMonitor.classifyTransport(
            isClientConnected = true,
            isLoopbackPeer = true,
            isUsbConnected = false,
            isAdbActive = false,
            isUdpMode = true
        )
        assertEquals(ConnectionTransportType.USB_ADB_FORWARD, transport)
        assertEquals("USB (adb forward tcp:47822)", transport.getBadgeText(47822))
    }

    @Test
    fun classifyTransportUsbWhenUsbAndAdbActive() {
        val transport = UsbConnectionMonitor.classifyTransport(
            isClientConnected = true,
            isLoopbackPeer = false,
            isUsbConnected = true,
            isAdbActive = true,
            isUdpMode = false
        )
        assertEquals(ConnectionTransportType.USB_ADB_FORWARD, transport)
        assertEquals("USB (adb forward tcp:47822)", transport.getBadgeText())
    }

    @Test
    fun classifyTransportWifiUdpWhenNonLoopbackUdp() {
        val transport = UsbConnectionMonitor.classifyTransport(
            isClientConnected = true,
            isLoopbackPeer = false,
            isUsbConnected = false,
            isAdbActive = false,
            isUdpMode = true
        )
        assertEquals(ConnectionTransportType.WIFI_UDP, transport)
        assertEquals("WiFi (UDP 4K60)", transport.getBadgeText())
    }

    @Test
    fun classifyTransportWifiRtspWhenNonLoopbackRtsp() {
        val transport = UsbConnectionMonitor.classifyTransport(
            isClientConnected = true,
            isLoopbackPeer = false,
            isUsbConnected = false,
            isAdbActive = false,
            isUdpMode = false
        )
        assertEquals(ConnectionTransportType.WIFI_RTSP, transport)
        assertEquals("WiFi (RTSP)", transport.getBadgeText())
    }
}

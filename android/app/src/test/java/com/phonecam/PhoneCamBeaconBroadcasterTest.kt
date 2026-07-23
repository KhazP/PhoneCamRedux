package com.phonecam

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class PhoneCamBeaconBroadcasterTest {
    @Test
    fun beaconJsonContainsRequiredFields() {
        val json = PhoneCamBeaconBroadcaster.buildBeaconJson(
            deviceId = "pixel-8-pro-id",
            deviceName = "Google Pixel 8 Pro",
            localIp = "192.168.1.50",
            pairCode = "123456",
            state = "streaming",
            width = 3840,
            height = 2160,
            fps = 60,
            timestampMs = 1700000000000L
        )

        assertTrue(json.contains("\"magic\": \"PHONECAM_BEACON\""))
        assertTrue(json.contains("\"version\": 2"))
        assertTrue(json.contains("\"device_id\": \"pixel-8-pro-id\""))
        assertTrue(json.contains("\"device_name\": \"Google Pixel 8 Pro\""))
        assertTrue(json.contains("\"platform\": \"android\""))
        assertTrue(json.contains("\"ip\": \"192.168.1.50\""))
        assertTrue(json.contains("\"pair_code\": \"123456\""))
        assertTrue(json.contains("\"state\": \"streaming\""))
        assertTrue(json.contains("\"width\": 3840"))
        assertTrue(json.contains("\"height\": 2160"))
        assertTrue(json.contains("\"fps\": 60"))
    }

    @Test
    fun blankDeviceNameDefaultsToAndroidPhone() {
        val json = PhoneCamBeaconBroadcaster.buildBeaconJson(
            deviceId = "dev-123",
            deviceName = "   ",
            localIp = "127.0.0.1",
            pairCode = "000000",
            state = "idle",
            width = 1920,
            height = 1080,
            fps = 30,
            timestampMs = 1000L
        )
        assertTrue(json.contains("\"device_name\": \"Android Phone\""))
    }
}

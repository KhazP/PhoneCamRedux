package com.phonecam.stream4k

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class MjpegEncoderTest {

    @Test
    fun testIsValidJpegDetectsSoiAndEoi() {
        val validJpeg = byteArrayOf(0xFF.toByte(), 0xD8.toByte(), 0x11, 0x22, 0xFF.toByte(), 0xD9.toByte())
        val invalidJpeg = byteArrayOf(0x00, 0xD8.toByte(), 0x11, 0x22, 0xFF.toByte(), 0xD9.toByte())
        val shortBytes = byteArrayOf(0xFF.toByte(), 0xD8.toByte())

        assertTrue(MjpegEncoder.isValidJpeg(validJpeg))
        assertFalse(MjpegEncoder.isValidJpeg(invalidJpeg))
        assertFalse(MjpegEncoder.isValidJpeg(shortBytes))
    }

    @Test
    fun testWrapMultipartFrameFormatsHeaderAndFooter() {
        val jpegBytes = byteArrayOf(0xFF.toByte(), 0xD8.toByte(), 0x00, 0xFF.toByte(), 0xD9.toByte())
        val wrapped = MjpegEncoder.wrapMultipartFrame(jpegBytes)
        val text = String(wrapped, Charsets.UTF_8)

        assertTrue(text.startsWith("--frame_boundary_phonecam\r\n"))
        assertTrue(text.contains("Content-Type: image/jpeg\r\n"))
        assertTrue(text.contains("Content-Length: 5\r\n\r\n"))
        assertTrue(text.endsWith("\r\n"))
    }
}

package com.phonecam.stream4k

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayOutputStream

class HevcFormatDetectorTest {

    @Test
    fun testDetectAnnexBFormat() {
        val annexB3 = byteArrayOf(0, 0, 1, 0x40, 0x01)
        val annexB4 = byteArrayOf(0, 0, 0, 1, 0x42, 0x01)

        assertEquals(HevcFormatDetector.HevcFormat.ANNEX_B, HevcFormatDetector.detectFormat(annexB3))
        assertEquals(HevcFormatDetector.HevcFormat.ANNEX_B, HevcFormatDetector.detectFormat(annexB4))
        assertTrue(HevcFormatDetector.isAnnexB(annexB3))
        assertTrue(HevcFormatDetector.isAnnexB(annexB4))
    }

    @Test
    fun testDetectLengthPrefixedFormatAndConvert() {
        // NAL length 4 followed by NAL header 0x2601 (type 19 IDR) and 2 payload bytes
        val nalPayload = byteArrayOf(0x26, 0x01, 0xAA.toByte(), 0xBB.toByte())
        val lengthPrefixed = byteArrayOf(0, 0, 0, 4) + nalPayload

        val format = HevcFormatDetector.detectFormat(lengthPrefixed)
        assertEquals(HevcFormatDetector.HevcFormat.LENGTH_PREFIXED, format)

        val annexB = HevcFormatDetector.toAnnexB(lengthPrefixed)
        val expected = byteArrayOf(0, 0, 0, 1) + nalPayload
        assertArrayEquals(expected, annexB)
    }

    @Test
    fun testDetectHvccRecordAndConvert() {
        // Build minimal ISO 14496-15 hvcC record
        val vps = byteArrayOf(0x40, 0x01, 0x0C)
        val sps = byteArrayOf(0x42, 0x01, 0x01)

        val out = ByteArrayOutputStream()
        out.write(1) // configurationVersion
        out.write(ByteArray(21)) // profile/tier/level spatial specs (21 bytes)
        out.write(2) // numOfArrays = 2

        // Array 0: VPS
        out.write(32) // array_completeness | nal_type 32
        out.write(0); out.write(1) // numNalus = 1
        out.write(0); out.write(vps.size) // nalLen
        out.write(vps)

        // Array 1: SPS
        out.write(33) // array_completeness | nal_type 33
        out.write(0); out.write(1) // numNalus = 1
        out.write(0); out.write(sps.size) // nalLen
        out.write(sps)

        val hvccBytes = out.toByteArray()
        val format = HevcFormatDetector.detectFormat(hvccBytes)
        assertEquals(HevcFormatDetector.HevcFormat.HVCC_RECORD, format)

        val annexB = HevcFormatDetector.toAnnexB(hvccBytes)
        val expected = byteArrayOf(0, 0, 0, 1) + vps + byteArrayOf(0, 0, 0, 1) + sps
        assertArrayEquals(expected, annexB)
    }

    @Test
    fun testContainsParameterSets() {
        val vps = byteArrayOf(0, 0, 0, 1, 0x40, 0x01)
        val slice = byteArrayOf(0, 0, 0, 1, 0x26, 0x01)

        assertTrue(HevcFormatDetector.containsParameterSets(vps))
        assertFalse(HevcFormatDetector.containsParameterSets(slice))
    }

    @Test
    fun testSummarizeAu() {
        val vps = byteArrayOf(0x40, 0x01, 0x01)
        val sps = byteArrayOf(0x42, 0x01, 0x02)
        val au = byteArrayOf(0, 0, 0, 1) + vps + byteArrayOf(0, 0, 0, 1) + sps

        val summary = HevcFormatDetector.summarizeAu(au)
        assertEquals(2, summary.nalCount)
        assertEquals(listOf(32, 33), summary.nalTypes)
        assertEquals(au.size, summary.byteLength)
        assertEquals(64, summary.sha256Hex.length)
    }
}

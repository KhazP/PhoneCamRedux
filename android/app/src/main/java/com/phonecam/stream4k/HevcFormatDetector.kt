package com.phonecam.stream4k

import java.io.ByteArrayOutputStream
import java.security.MessageDigest

/**
 * Format detector and bitstream normalizer for HEVC (H.265) video streams.
 *
 * Supports detection and conversion between:
 * - Annex-B (3 or 4 byte start codes: 00 00 01 or 00 00 00 01)
 * - Length-prefixed NAL units (4-byte length prefix)
 * - ISO/IEC 14496-15 hvcC DecoderConfigurationRecord (csd-0)
 */
object HevcFormatDetector {

    enum class HevcFormat {
        ANNEX_B,
        LENGTH_PREFIXED,
        HVCC_RECORD,
        UNKNOWN
    }

    data class AuSummary(
        val nalCount: Int,
        val nalTypes: List<Int>,
        val byteLength: Int,
        val sha256Hex: String
    )

    fun detectFormat(data: ByteArray): HevcFormat {
        if (data.isEmpty()) return HevcFormat.UNKNOWN
        if (isAnnexB(data)) return HevcFormat.ANNEX_B
        if (isHvccRecord(data)) return HevcFormat.HVCC_RECORD
        if (isLengthPrefixed(data)) return HevcFormat.LENGTH_PREFIXED
        return HevcFormat.UNKNOWN
    }

    fun isAnnexB(data: ByteArray): Boolean {
        if (data.size < 3) return false
        if (data[0] == 0.toByte() && data[1] == 0.toByte() && data[2] == 1.toByte()) return true
        if (data.size >= 4 && data[0] == 0.toByte() && data[1] == 0.toByte() && data[2] == 0.toByte() && data[3] == 1.toByte()) return true
        return false
    }

    private fun isLengthPrefixed(data: ByteArray): Boolean {
        if (data.size < 5) return false
        val len = ((data[0].toInt() and 0xFF) shl 24) or
                  ((data[1].toInt() and 0xFF) shl 16) or
                  ((data[2].toInt() and 0xFF) shl 8) or
                  (data[3].toInt() and 0xFF)
        if (len <= 0 || 4 + len > data.size) return false
        // NAL header forbidden_zero_bit must be 0
        val forbiddenBit = (data[4].toInt() shr 7) and 0x01
        val nalType = (data[4].toInt() shr 1) and 0x3F
        return forbiddenBit == 0 && nalType in 0..63
    }

    private fun isHvccRecord(data: ByteArray): Boolean {
        if (data.size < 23) return false
        if (isAnnexB(data)) return false
        // ISO 14496-15 configurationVersion is 1
        if ((data[0].toInt() and 0xFF) != 1) return false
        // Validate array count at offset 22
        val numArrays = data[22].toInt() and 0xFF
        return numArrays in 1..32
    }

    /**
     * Converts input ByteArray into canonical Annex-B format with 4-byte start codes.
     */
    fun toAnnexB(data: ByteArray): ByteArray {
        if (data.isEmpty()) return data
        return when (detectFormat(data)) {
            HevcFormat.ANNEX_B -> data
            HevcFormat.LENGTH_PREFIXED -> lengthPrefixedToAnnexB(data)
            HevcFormat.HVCC_RECORD -> hvccToAnnexB(data)
            HevcFormat.UNKNOWN -> {
                if (isAnnexB(data)) data else byteArrayOf(0, 0, 0, 1) + data
            }
        }
    }

    fun containsParameterSets(data: ByteArray): Boolean {
        val annexB = toAnnexB(data)
        val nals = RtpHevcPacketizer.splitAnnexB(annexB)
        return nals.any { nal ->
            val type = RtpHevcPacketizer.nalType(nal)
            type == 32 || type == 33 || type == 34 // VPS, SPS, PPS
        }
    }

    fun summarizeAu(data: ByteArray): AuSummary {
        val annexB = toAnnexB(data)
        val nals = RtpHevcPacketizer.splitAnnexB(annexB)
        val nalTypes = nals.map { RtpHevcPacketizer.nalType(it) }
        val sha256Hex = computeSha256(annexB)
        return AuSummary(
            nalCount = nals.size,
            nalTypes = nalTypes,
            byteLength = annexB.size,
            sha256Hex = sha256Hex
        )
    }

    private fun lengthPrefixedToAnnexB(data: ByteArray): ByteArray {
        val out = ByteArrayOutputStream()
        var offset = 0
        while (offset + 4 <= data.size) {
            val len = ((data[offset].toInt() and 0xFF) shl 24) or
                      ((data[offset + 1].toInt() and 0xFF) shl 16) or
                      ((data[offset + 2].toInt() and 0xFF) shl 8) or
                      (data[offset + 3].toInt() and 0xFF)
            offset += 4
            if (len <= 0 || offset + len > data.size) break
            out.write(byteArrayOf(0, 0, 0, 1))
            out.write(data, offset, len)
            offset += len
        }
        return if (out.size() > 0) out.toByteArray() else data
    }

    private fun hvccToAnnexB(data: ByteArray): ByteArray {
        val out = ByteArrayOutputStream()
        try {
            val numArrays = data[22].toInt() and 0xFF
            var offset = 23
            for (i in 0 until numArrays) {
                if (offset + 3 > data.size) break
                // skip array_completeness/reserved/nal_unit_type byte
                offset++
                val numNalus = ((data[offset].toInt() and 0xFF) shl 8) or (data[offset + 1].toInt() and 0xFF)
                offset += 2
                for (j in 0 until numNalus) {
                    if (offset + 2 > data.size) break
                    val nalLen = ((data[offset].toInt() and 0xFF) shl 8) or (data[offset + 1].toInt() and 0xFF)
                    offset += 2
                    if (offset + nalLen > data.size) break
                    out.write(byteArrayOf(0, 0, 0, 1))
                    out.write(data, offset, nalLen)
                    offset += nalLen
                }
            }
        } catch (_: Exception) {
            return data
        }
        return if (out.size() > 0) out.toByteArray() else data
    }

    fun computeSha256(data: ByteArray): String {
        val digest = MessageDigest.getInstance("SHA-256").digest(data)
        return digest.joinToString("") { "%02x".format(it) }
    }
}

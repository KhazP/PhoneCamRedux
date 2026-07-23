package com.phonecam.stream4k

import java.io.ByteArrayOutputStream

/**
 * Encapsulates MJPEG reference mode frame generation.
 *
 * Produces HTTP multipart boundary frames and standalone JPEG access units
 * with SOI (0xFFD8) and EOI (0xFFD9) verification.
 */
object MjpegEncoder {
    const val BOUNDARY = "frame_boundary_phonecam"
    const val CONTENT_TYPE_MULTIPART = "multipart/x-mixed-replace; boundary=$BOUNDARY"

    data class MjpegFrame(
        val jpegData: ByteArray,
        val ptsUs: Long,
        val isValidJpeg: Boolean
    )

    fun createFrame(jpegBytes: ByteArray, ptsUs: Long): MjpegFrame {
        val valid = isValidJpeg(jpegBytes)
        return MjpegFrame(jpegBytes, ptsUs, valid)
    }

    fun isValidJpeg(data: ByteArray): Boolean {
        if (data.size < 4) return false
        val hasSoi = (data[0].toInt() and 0xFF) == 0xFF && (data[1].toInt() and 0xFF) == 0xD8
        val hasEoi = (data[data.size - 2].toInt() and 0xFF) == 0xFF && (data[data.size - 1].toInt() and 0xFF) == 0xD9
        return hasSoi && hasEoi
    }

    fun wrapMultipartFrame(jpegBytes: ByteArray): ByteArray {
        val header = "--$BOUNDARY\r\n" +
            "Content-Type: image/jpeg\r\n" +
            "Content-Length: ${jpegBytes.size}\r\n\r\n"
        val headerBytes = header.toByteArray(Charsets.UTF_8)
        val footerBytes = "\r\n".toByteArray(Charsets.UTF_8)

        val out = ByteArrayOutputStream(headerBytes.size + jpegBytes.size + footerBytes.size)
        out.write(headerBytes)
        out.write(jpegBytes)
        out.write(footerBytes)
        return out.toByteArray()
    }
}

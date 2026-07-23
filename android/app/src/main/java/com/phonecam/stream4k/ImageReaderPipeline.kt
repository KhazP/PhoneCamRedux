package com.phonecam.stream4k

import android.graphics.ImageFormat
import android.graphics.Rect
import android.graphics.YuvImage
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CaptureRequest
import android.media.Image
import android.media.ImageReader
import android.os.Handler
import android.os.HandlerThread
import android.util.Log
import android.view.Surface
import java.io.ByteArrayOutputStream
import java.util.concurrent.atomic.AtomicLong

/**
 * ImageReader capture pipeline featuring strict buffer semantics (maxImages=4,
 * non-blocking acquireLatestImage, mandatory close in try-finally) and
 * MJPEG reference mode encoding for CPU frame processing or MJPEG streaming.
 */
class ImageReaderPipeline {
    interface Callback {
        fun onMjpegFrame(jpegBytes: ByteArray, ptsUs: Long)
        fun onError(message: String)
    }

    var callback: Callback? = null

    private var imageReader: ImageReader? = null
    private var handlerThread: HandlerThread? = null
    private var handler: Handler? = null
    @Volatile private var running = false

    val framesReceived = AtomicLong(0)
    val framesDropped = AtomicLong(0)
    val framesProcessed = AtomicLong(0)

    @Synchronized
    fun createSurface(width: Int, height: Int, format: Int = ImageFormat.JPEG, maxImages: Int = MAX_IMAGES): Surface {
        close()
        val thread = HandlerThread("PhoneCamImageReader").apply { start() }
        handlerThread = thread
        val readerHandler = Handler(thread.looper)
        handler = readerHandler

        val reader = ImageReader.newInstance(width, height, format, maxImages)
        reader.setOnImageAvailableListener({ ir ->
            handleImageAvailable(ir)
        }, readerHandler)

        imageReader = reader
        running = true
        Log.i(TAG, "ImageReader surface created (${width}x$height, format=$format, maxImages=$maxImages)")
        return reader.surface
    }

    private fun handleImageAvailable(reader: ImageReader) {
        if (!running) return
        framesReceived.incrementAndGet()

        // Semantics: Acquire latest image to skip stale frames under lag.
        val image: Image = try {
            reader.acquireLatestImage() ?: return
        } catch (e: Exception) {
            Log.w(TAG, "ImageReader acquireLatestImage failed", e)
            return
        }

        try {
            val ptsUs = image.timestamp / 1_000L
            val jpegBytes = convertImageToJpeg(image)
            if (jpegBytes != null && jpegBytes.isNotEmpty()) {
                framesProcessed.incrementAndGet()
                callback?.onMjpegFrame(jpegBytes, ptsUs)
            } else {
                framesDropped.incrementAndGet()
            }
        } catch (e: Exception) {
            framesDropped.incrementAndGet()
            callback?.onError("Image conversion error: ${e.message}")
        } finally {
            // Mandatory buffer release semantics: close() must always run in finally
            try {
                image.close()
            } catch (e: Exception) {
                Log.w(TAG, "Image close failed", e)
            }
        }
    }

    /** Converts Image (JPEG or YUV_420_888) to compressed JPEG byte array. */
    fun convertImageToJpeg(image: Image): ByteArray? {
        return when (image.format) {
            ImageFormat.JPEG -> extractJpegFromImage(image)
            ImageFormat.YUV_420_888 -> convertYuv420ToJpeg(image)
            else -> null
        }
    }

    private fun extractJpegFromImage(image: Image): ByteArray? {
        val planes = image.planes
        if (planes.isEmpty()) return null
        val buffer = planes[0].buffer
        val bytes = ByteArray(buffer.remaining())
        buffer.get(bytes)
        return bytes
    }

    private fun convertYuv420ToJpeg(image: Image, quality: Int = 85): ByteArray? {
        val width = image.width
        val height = image.height
        val planes = image.planes
        if (planes.size < 3) return null

        val yBuffer = planes[0].buffer
        val uBuffer = planes[1].buffer
        val vBuffer = planes[2].buffer

        val ySize = yBuffer.remaining()
        val uSize = uBuffer.remaining()
        val vSize = vBuffer.remaining()

        val nv21 = ByteArray(ySize + uSize + vSize)

        // Copy Y
        yBuffer.get(nv21, 0, ySize)

        // Copy UV (interleaved NV21: V followed by U)
        val vRowStride = planes[2].rowStride
        val vPixelStride = planes[2].pixelStride
        val uRowStride = planes[1].rowStride
        val uPixelStride = planes[1].pixelStride

        var offset = ySize
        val uvHeight = height / 2
        val uvWidth = width / 2

        for (row in 0 until uvHeight) {
            for (col in 0 until uvWidth) {
                val vIndex = row * vRowStride + col * vPixelStride
                val uIndex = row * uRowStride + col * uPixelStride
                if (vIndex < vSize && uIndex < uSize) {
                    nv21[offset++] = vBuffer.get(vIndex)
                    nv21[offset++] = uBuffer.get(uIndex)
                }
            }
        }

        val out = ByteArrayOutputStream()
        val yuvImage = YuvImage(nv21, ImageFormat.NV21, width, height, null)
        val rect = Rect(0, 0, width, height)
        val success = yuvImage.compressToJpeg(rect, quality, out)
        return if (success) out.toByteArray() else null
    }

    @Synchronized
    fun close() {
        running = false
        try {
            imageReader?.close()
        } catch (e: Exception) {
            Log.w(TAG, "ImageReader close failed", e)
        }
        imageReader = null
        handlerThread?.quitSafely()
        handlerThread = null
        handler = null
    }

    companion object {
        private const val TAG = "ImageReaderPipeline"
        const val MAX_IMAGES = 4
    }
}

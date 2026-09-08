package com.phonecam.stream4k

import android.annotation.SuppressLint
import android.content.Context
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraConstrainedHighSpeedCaptureSession
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CameraManager
import android.hardware.camera2.CaptureRequest
import android.hardware.camera2.params.OutputConfiguration
import android.hardware.camera2.params.SessionConfiguration
import android.os.Handler
import android.os.HandlerThread
import android.util.Log
import android.util.Range
import android.util.Size
import android.view.Surface
import java.util.concurrent.Executor

/**
 * Camera2 capture pipeline that feeds the HEVC encoder input surface only
 * (no preview, no image reader). Uses a constrained high-speed capture
 * session when the chosen ladder requires one.
 */
class Camera2Pipeline(context: Context) {
    interface StateCallback {
        fun onStreamingStarted()
        fun onStreamingStopped()
        fun onError(message: String)
    }

    var stateCallback: StateCallback? = null

    private val cameraManager = context.getSystemService(CameraManager::class.java)
    private var handlerThread: HandlerThread? = null
    private var handler: Handler? = null
    private var cameraDevice: CameraDevice? = null
    private var captureSession: CameraCaptureSession? = null
    @Volatile private var active = false
    private var generation = 0L

    // Caller verifies CAMERA permission before calling open().
    @SuppressLint("MissingPermission")
    @Synchronized
    fun open(ladder: Ladder, encoderSurface: Surface) {
        close()
        val manager = cameraManager
        if (manager == null) {
            stateCallback?.onError("CameraManager unavailable")
            return
        }
        val thread = HandlerThread("PhoneCam4kCamera").apply { start() }
        handlerThread = thread
        val cameraHandler = Handler(thread.looper)
        handler = cameraHandler
        val token = generation
        val cameraId = ladder.cameraId ?: findBackCameraId(manager)
        if (cameraId == null) {
            stateCallback?.onError("No back camera found")
            stopHandlerThread()
            return
        }
        try {
            active = true
            manager.openCamera(cameraId, object : CameraDevice.StateCallback() {
                override fun onOpened(device: CameraDevice) {
                    synchronized(this@Camera2Pipeline) {
                        if (!active || token != generation) {
                            device.close()
                            return
                        }
                        cameraDevice = device
                    }
                    createSession(device, ladder, encoderSurface, cameraHandler, token)
                }

                override fun onDisconnected(device: CameraDevice) {
                    device.close()
                    failIfCurrent(token, "Camera disconnected")
                }

                override fun onError(device: CameraDevice, error: Int) {
                    device.close()
                    failIfCurrent(token, "Camera error $error")
                }
            }, cameraHandler)
        } catch (e: Exception) {
            active = false
            stateCallback?.onError("Camera open failed: ${e.message}")
            stopHandlerThread()
        }
    }

    @Synchronized
    fun close() {
        generation++
        active = false
        // A constrained high-speed session MUST have its repeating burst stopped and
        // in-flight captures aborted BEFORE close(); tearing it down with an active
        // setRepeatingBurst wedges the camera HAL (Camera2 -110 timeout on the next
        // open). Each step is guarded because the session may already be half-dead.
        captureSession?.let { s ->
            try { s.stopRepeating() } catch (e: Exception) { Log.w(TAG, "stopRepeating failed", e) }
            try { s.abortCaptures() } catch (e: Exception) { Log.w(TAG, "abortCaptures failed", e) }
            try { s.close() } catch (e: Exception) { Log.w(TAG, "Session close failed", e) }
        }
        captureSession = null
        try {
            cameraDevice?.close()
        } catch (e: Exception) {
            Log.w(TAG, "Camera close failed", e)
        }
        cameraDevice = null
        stopHandlerThread()
    }

    @Synchronized
    private fun failIfCurrent(token: Long, message: String) {
        if (token != generation) return
        close()
        stateCallback?.onError(message)
    }

    private fun stopHandlerThread() {
        handlerThread?.quitSafely()
        handlerThread = null
        handler = null
    }

    private fun createSession(device: CameraDevice, ladder: Ladder, surface: Surface, cameraHandler: Handler, token: Long) {
        try {
            val characteristics = cameraManager?.getCameraCharacteristics(device.id)
            val availableFpsRanges = characteristics?.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES)
            Log.i(TAG, "Camera2 CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES: ${availableFpsRanges?.contentToString()}")

            val configMap = characteristics?.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)
            val highSpeedRanges = try {
                configMap?.getHighSpeedVideoFpsRangesFor(Size(ladder.width, ladder.height))
            } catch (e: Exception) {
                null
            }
            if (ladder.needsHighSpeedSession) {
                Log.i(TAG, "Camera2 HighSpeedVideoFpsRanges for ${ladder.width}x${ladder.height}: ${highSpeedRanges?.contentToString()}")
            }

            val rangeSource = if (ladder.needsHighSpeedSession && highSpeedRanges != null && highSpeedRanges.isNotEmpty()) {
                highSpeedRanges
            } else {
                availableFpsRanges
            }

            // This device exposes NO normal-session 60fps at any resolution (every
            // output's min frame duration is 33ms = 30fps); 1080p60 exists only as a
            // constrained high-speed config. So 60fps must go through the high-speed
            // session. The close() teardown fix (stopRepeating + abortCaptures) is what
            // keeps that session from wedging the HAL on stop/restart.
            var selectedRange = selectBestFpsRange(rangeSource, ladder.fps)
            // For a high-speed session, this device only advertises FIXED ranges of
            // [120,120]/[240,240] (and variable [30,120]/[30,240]) for 1080p — no
            // [60,60]. Variable ranges reliably CHIUSECASE-timeout here, so pick the
            // lowest FIXED range >= target and drop frames down to the target rate.
            if (ladder.needsHighSpeedSession && highSpeedRanges != null) {
                val fixed = highSpeedRanges.filter { it.lower == it.upper && it.upper >= ladder.fps }
                    .minByOrNull { it.upper }
                if (fixed != null) selectedRange = fixed
            }
            Log.i(TAG, "Camera2 selected AE FPS range: $selectedRange for target ${ladder.fps} fps (high-speed: ${ladder.needsHighSpeedSession})")

            val request = device.createCaptureRequest(CameraDevice.TEMPLATE_RECORD).apply {
                addTarget(surface)
                set(CaptureRequest.CONTROL_MODE, CaptureRequest.CONTROL_MODE_AUTO)
                set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, selectedRange)
            }.build()

            val sessionStateCallback = object : CameraCaptureSession.StateCallback() {
                override fun onConfigured(session: CameraCaptureSession) {
                    synchronized(this@Camera2Pipeline) {
                        if (!active || token != generation || cameraDevice !== device) {
                            session.close()
                            return
                        }
                        captureSession = session
                        startRepeating(session, ladder, request, cameraHandler, token)
                    }
                }

                override fun onConfigureFailed(session: CameraCaptureSession) {
                    session.close()
                    failIfCurrent(token, "Capture session configuration failed")
                }

                override fun onClosed(session: CameraCaptureSession) {
                    synchronized(this@Camera2Pipeline) {
                        if (token == generation) stateCallback?.onStreamingStopped()
                    }
                }
            }

            if (ladder.needsHighSpeedSession) {
                if (android.os.Build.VERSION.SDK_INT < android.os.Build.VERSION_CODES.P) {
                    @Suppress("DEPRECATION")
                    device.createConstrainedHighSpeedCaptureSession(listOf(surface), sessionStateCallback, cameraHandler)
                    return
                }
                val configuration = SessionConfiguration(
                    SessionConfiguration.SESSION_HIGH_SPEED,
                    listOf(OutputConfiguration(surface)),
                    HandlerExecutor(cameraHandler),
                    sessionStateCallback
                )
                device.createCaptureSession(configuration)
            } else {
                @Suppress("DEPRECATION")
                device.createCaptureSession(listOf(surface), sessionStateCallback, cameraHandler)
            }
        } catch (e: Exception) {
            failIfCurrent(token, "Capture session create failed: ${e.message}")
        }
    }

    private fun startRepeating(
        session: CameraCaptureSession,
        ladder: Ladder,
        request: CaptureRequest,
        cameraHandler: Handler,
        token: Long
    ) {
        try {
            val captureCallback = object : CameraCaptureSession.CaptureCallback() {
                private var frameCount = 0L
                private var lastLogTimeNs = 0L

                override fun onCaptureCompleted(
                    session: CameraCaptureSession,
                    request: CaptureRequest,
                    result: android.hardware.camera2.TotalCaptureResult
                ) {
                    val sensorTimestampNs = result.get(android.hardware.camera2.CaptureResult.SENSOR_TIMESTAMP) ?: return
                    frameCount++
                    if (lastLogTimeNs == 0L) {
                        lastLogTimeNs = sensorTimestampNs
                    } else {
                        val elapsedNs = sensorTimestampNs - lastLogTimeNs
                        if (elapsedNs >= 5_000_000_000L) { // Log every 5 seconds
                            val fps = (frameCount * 1_000_000_000.0) / elapsedNs
                            Log.i(TAG, "Camera2 Sensor FPS: %.2f (frames: %d)".format(fps, frameCount))
                            frameCount = 0L
                            lastLogTimeNs = sensorTimestampNs
                        }
                    }
                }
            }

            if (ladder.needsHighSpeedSession) {
                val highSpeedSession = session as CameraConstrainedHighSpeedCaptureSession
                val burst = highSpeedSession.createHighSpeedRequestList(request)
                highSpeedSession.setRepeatingBurst(burst, captureCallback, cameraHandler)
            } else {
                session.setRepeatingRequest(request, captureCallback, cameraHandler)
            }
            stateCallback?.onStreamingStarted()
        } catch (e: Exception) {
            failIfCurrent(token, "Repeating request failed: ${e.message}")
        }
    }

    private fun findBackCameraId(manager: CameraManager): String? {
        return try {
            manager.cameraIdList.firstOrNull { cameraId ->
                val characteristics = manager.getCameraCharacteristics(cameraId)
                characteristics.get(CameraCharacteristics.LENS_FACING) ==
                    CameraCharacteristics.LENS_FACING_BACK &&
                    characteristics.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP) != null
            } ?: manager.cameraIdList.firstOrNull()
        } catch (e: Exception) {
            null
        }
    }

    private class HandlerExecutor(private val handler: Handler) : Executor {
        override fun execute(command: Runnable) {
            handler.post(command)
        }
    }

    companion object {
        private const val TAG = "Camera2Pipeline"

        fun selectBestFpsBounds(availableFpsRanges: List<Pair<Int, Int>>, targetFps: Int): Pair<Int, Int> {
            if (availableFpsRanges.isEmpty()) return Pair(targetFps, targetFps)

            // Rule 3: Prefer exact [target, target] only when explicitly advertised
            val exactMatch = availableFpsRanges.find { it.first == targetFps && it.second == targetFps }
            if (exactMatch != null) return exactMatch

            // Rule 4: Choose an advertised range whose upper bound equals target, preferring highest lower bound
            val exactUpperMatches = availableFpsRanges.filter { it.second == targetFps }
            if (exactUpperMatches.isNotEmpty()) {
                return exactUpperMatches.maxByOrNull { it.first }!!
            }

            // Otherwise, choose higher or equal upper bound
            val higherOrEqual = availableFpsRanges.filter { it.second >= targetFps }
            if (higherOrEqual.isNotEmpty()) {
                return higherOrEqual.minByOrNull { it.second - targetFps }!!
            }

            // Fallback to highest available upper bound
            return availableFpsRanges.maxByOrNull { it.second }!!
        }

        fun selectBestFpsRange(availableFpsRanges: Array<Range<Int>>?, targetFps: Int): Range<Int> {
            if (availableFpsRanges == null || availableFpsRanges.isEmpty()) return Range(targetFps, targetFps)
            val pairs = try {
                availableFpsRanges.map { Pair(it.lower, it.upper) }
            } catch (e: Exception) {
                emptyList()
            }
            val best = selectBestFpsBounds(pairs, targetFps)
            return Range(best.first, best.second)
        }
    }
}

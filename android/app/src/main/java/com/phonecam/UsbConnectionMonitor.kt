package com.phonecam

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.Build

enum class ConnectionTransportType {
    DISCONNECTED,
    WIFI_UDP,
    WIFI_RTSP,
    USB_ADB_FORWARD;

    fun getBadgeText(controlPort: Int = 47822): String {
        return when (this) {
            USB_ADB_FORWARD -> "USB (adb forward tcp:$controlPort)"
            WIFI_UDP -> "WiFi (UDP 4K60)"
            WIFI_RTSP -> "WiFi (RTSP)"
            DISCONNECTED -> "Disconnected"
        }
    }
}

class UsbConnectionMonitor(
    private val context: Context,
    private val onStatusChanged: (isUsbConnected: Boolean, isAdbActive: Boolean) -> Unit
) {
    private var receiver: BroadcastReceiver? = null

    fun start() {
        if (receiver != null) return
        receiver = object : BroadcastReceiver() {
            override fun onReceive(ctx: Context?, intent: Intent?) {
                if (intent?.action == "android.hardware.usb.action.USB_STATE") {
                    val connected = intent.getBooleanExtra("connected", false)
                    val adb = intent.getBooleanExtra("adb", false)
                    onStatusChanged(connected, adb)
                }
            }
        }
        val filter = IntentFilter("android.hardware.usb.action.USB_STATE")
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            context.registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED)
        } else {
            context.registerReceiver(receiver, filter)
        }
    }

    fun stop() {
        receiver?.let {
            try {
                context.unregisterReceiver(it)
            } catch (_: Exception) {}
        }
        receiver = null
    }

    companion object {
        fun classifyTransport(
            isClientConnected: Boolean,
            isLoopbackPeer: Boolean,
            isUsbConnected: Boolean,
            isAdbActive: Boolean,
            isUdpMode: Boolean
        ): ConnectionTransportType {
            if (!isClientConnected) return ConnectionTransportType.DISCONNECTED
            if (isLoopbackPeer || (isUsbConnected && isAdbActive)) {
                return ConnectionTransportType.USB_ADB_FORWARD
            }
            return if (isUdpMode) ConnectionTransportType.WIFI_UDP else ConnectionTransportType.WIFI_RTSP
        }
    }
}

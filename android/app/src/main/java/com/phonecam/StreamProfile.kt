package com.phonecam

enum class StreamProfile(
    val id: String,
    val label: String,
    val width: Int,
    val height: Int,
    val fps: Int,
    val bitrateBps: Int
) {
    EFFICIENT("efficient", "Efficient (540p)", 960, 540, 30, 1_200_000),
    BALANCED("balanced", "720p30", 1280, 720, 30, 1_800_000),
    MOTION("motion", "720p60", 1280, 720, 60, 2_800_000),
    FHD_30FPS("fhd_30fps", "1080p30", 1920, 1080, 30, 6_000_000),
    FHD_60FPS("fhd_60fps", "1080p60", 1920, 1080, 60, 10_000_000);

    val summary: String
        get() = "$label: ${width}x$height @ ${fps} fps, ${bitrateBps / 1_000_000f} Mbps"

    companion object {
        val DEFAULT = EFFICIENT
        val MAX_BITRATE_BPS = entries.maxOf { it.bitrateBps }

        fun fromId(id: String?): StreamProfile {
            return entries.firstOrNull { it.id == id } ?: DEFAULT
        }
    }
}

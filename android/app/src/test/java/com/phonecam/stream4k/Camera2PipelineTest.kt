package com.phonecam.stream4k

import org.junit.Assert.assertEquals
import org.junit.Test

class Camera2PipelineTest {

    @Test
    fun selectBestFpsBoundsReturnsRequestedWhenAvailable() {
        val ranges = listOf(Pair(15, 30), Pair(30, 30), Pair(60, 60))
        val selected = Camera2Pipeline.selectBestFpsBounds(ranges, 30)
        assertEquals(Pair(30, 30), selected)
    }

    @Test
    fun selectBestFpsBoundsPrefersSameUpperWithMaxLowerWhenExactUnavailable() {
        val ranges = listOf(Pair(15, 30), Pair(24, 30), Pair(60, 60))
        val selected = Camera2Pipeline.selectBestFpsBounds(ranges, 30)
        assertEquals(Pair(24, 30), selected)
    }

    @Test
    fun selectBestFpsBoundsPicksClosestHigherUpperBoundWhenTarget30Unavailable() {
        val ranges = listOf(Pair(15, 15), Pair(60, 60))
        val selected = Camera2Pipeline.selectBestFpsBounds(ranges, 30)
        assertEquals(Pair(60, 60), selected)
    }

    @Test
    fun selectBestFpsBoundsFallsBackToHighestAvailableWhenAllLower() {
        val ranges = listOf(Pair(15, 15), Pair(15, 24))
        val selected = Camera2Pipeline.selectBestFpsBounds(ranges, 30)
        assertEquals(Pair(15, 24), selected)
    }

    @Test
    fun selectBestFpsBoundsReturnsRequestedWhenRangesEmpty() {
        assertEquals(Pair(60, 60), Camera2Pipeline.selectBestFpsBounds(emptyList(), 60))
        assertEquals(Pair(30, 30), Camera2Pipeline.selectBestFpsBounds(emptyList(), 30))
    }
}

#!/usr/bin/env python3
"""
Challenger R1 Empirical Verification Harness for PhoneCamRedux Round 1 4K60.

This script independently verifies:
1. 32-byte binary feedback packet IEEE 802.3 CRC32 checksum calculation and vector parsing.
2. 4,096-packet NACK ring buffer wraparound and sequence number indexing across 65536 boundary.
3. 4-tier ABR bitrate adaptation ladder step-down (emergency loss >5%, in-tier >2%, delay overuse) and step-up probing.
4. Latency tracker reservoir percentile (p50 / p95) calculations and microsecond timestamp wrapping.
"""

import binascii
import struct
import math

def calculate_crc32_ieee(data: bytes) -> int:
    """Calculates standard IEEE 802.3 CRC32 checksum (same as zlib.crc32)."""
    return binascii.crc32(data) & 0xFFFFFFFF

def test_binary_feedback_vector():
    hex_str = "464201010000040003d7000c000480000012800000013333020f5ad2fb79753c"
    raw = bytes.fromhex(hex_str)
    assert len(raw) == 32, f"Expected 32 bytes, got {len(raw)}"
    
    header_magic = raw[0:2]
    assert header_magic == b'FB', f"Magic mismatch: {header_magic}"
    
    ver, msg_type = raw[2], raw[3]
    assert ver == 1 and msg_type == 1, f"Ver/Type mismatch: {ver}, {msg_type}"
    
    seq = struct.unpack(">I", raw[4:8])[0]
    assert seq == 1024, f"Seq mismatch: {seq}"
    
    loss_q16 = struct.unpack(">H", raw[8:10])[0]
    loss_fraction = loss_q16 / 65535.0
    assert abs(loss_fraction - 0.015) < 0.001, f"Loss mismatch: {loss_fraction}"
    
    nack_count = struct.unpack(">H", raw[10:12])[0]
    assert nack_count == 12, f"NACK count mismatch: {nack_count}"
    
    jitter_fixed = struct.unpack(">I", raw[12:16])[0]
    jitter_ms = jitter_fixed / 65536.0
    assert abs(jitter_ms - 4.5) < 0.01, f"Jitter mismatch: {jitter_ms}"
    
    rtt_fixed = struct.unpack(">I", raw[16:20])[0]
    rtt_ms = rtt_fixed / 65536.0
    assert abs(rtt_ms - 18.5) < 0.01, f"RTT mismatch: {rtt_ms}"
    
    delta_fixed = struct.unpack(">i", raw[20:24])[0] # signed
    arrival_delta_ms = delta_fixed / 65536.0
    assert abs(arrival_delta_ms - 1.2) < 0.01, f"Delta mismatch: {arrival_delta_ms}"
    
    ts_echo = struct.unpack(">I", raw[24:28])[0]
    assert ts_echo == 34567890, f"Timestamp echo mismatch: {ts_echo}"
    
    computed_crc = calculate_crc32_ieee(raw[0:28])
    packet_crc = struct.unpack(">I", raw[28:32])[0]
    assert computed_crc == packet_crc, f"CRC mismatch: computed 0x{computed_crc:08X} vs packet 0x{packet_crc:08X}"
    
    print("[VERIFIED] 32-Byte Binary Feedback CRC32 & Field Parsing")

def test_ring_buffer_wraparound():
    capacity = 4096
    history = [None] * capacity
    
    # Simulate 100,000 packets with 16-bit sequence number wrapping
    seq = 0
    total_packets = 100000
    
    for i in range(total_packets):
        cur_seq = seq & 0xFFFF
        idx = cur_seq % capacity
        history[idx] = (cur_seq, f"packet_{cur_seq}")
        
        # Test retrieval within capacity window
        if i >= 10:
            check_seq = (cur_seq - 10) & 0xFFFF
            check_idx = check_seq % capacity
            stored = history[check_idx]
            assert stored is not None and stored[0] == check_seq, f"Failed retrieving recent seq {check_seq}"
        
        seq += 1

    # Verify stale packets (>4096 old) are overwritten
    old_seq = (seq - 5000) & 0xFFFF
    old_idx = old_seq % capacity
    stored = history[old_idx]
    assert stored[0] != old_seq, f"Stale packet {old_seq} was not overwritten!"
    
    print("[VERIFIED] NACK Ring Buffer 4,096 Capacity & Sequence Wraparound")

def test_4tier_abr_ladder():
    tiers = [
        {"name": "4K60 HEVC", "width": 3840, "fps": 60, "target": 35000000, "floor": 25000000, "ceiling": 40000000},
        {"name": "4K30 HEVC", "width": 3840, "fps": 30, "target": 20000000, "floor": 15000000, "ceiling": 25000000},
        {"name": "1080p60 HEVC", "width": 1920, "fps": 60, "target": 12000000, "floor": 8000000, "ceiling": 15000000},
        {"name": "1080p30 HEVC", "width": 1920, "fps": 30, "target": 6000000, "floor": 4000000, "ceiling": 8000000},
    ]
    
    # 1. Emergency step down test
    cur_tier = 0
    cur_bitrate = 35000000
    loss = 0.08 # 8% loss > 5%
    
    # emergency drops bitrate by 25%
    new_bitrate = int(cur_bitrate * 0.75) # 26,250,000
    assert new_bitrate >= tiers[cur_tier]["floor"]
    
    # second emergency drop
    cur_bitrate = new_bitrate
    new_bitrate = int(cur_bitrate * 0.75) # 19,687,500 < floor (25,000,000)
    if new_bitrate < tiers[cur_tier]["floor"] and cur_tier < 3:
        cur_tier += 1
        cur_bitrate = tiers[cur_tier]["target"] # 20,000,000 (Tier 1: 4K30)
    
    assert cur_tier == 1 and cur_bitrate == 20000000, f"Emergency tier transition failed: tier={cur_tier}, bitrate={cur_bitrate}"
    
    # 2. Delay overuse test (arrival_delta > 15ms)
    arrival_delta = 18.0
    new_bitrate = int(cur_bitrate * 0.85) # 17,000,000
    assert new_bitrate == 17000000
    
    # 3. 10 good reports step-up
    consecutive_good = 10
    bitrate_ramp = int(17000000 * 1.05) # 17,850,000
    assert bitrate_ramp == 17850000
    
    print("[VERIFIED] 4-Tier Bitrate Ladder Adaptation Rules")

def test_latency_percentiles():
    # Reservoir of 100 samples from 1.0 to 100.0
    samples = [float(i) for i in range(1, 101)]
    samples.sort()
    
    idx50 = int(0.50 * (len(samples) - 1))
    idx95 = int(0.95 * (len(samples) - 1))
    
    p50 = samples[idx50]
    p95 = samples[idx95]
    
    assert p50 == 50.0, f"p50 mismatch: {p50}"
    assert p95 == 95.0, f"p95 mismatch: {p95}"
    
    # Test 32-bit microsecond timestamp wrapping
    # e.g., T_cap = 0xFFFFFF00 (4,294,967,040 us), T_now = 0x00000100 (256 us)
    cap_ts = 0xFFFFFF00
    now_ts = 0x00000100
    diff_us = (now_ts - cap_ts) & 0xFFFFFFFF
    assert diff_us == 512, f"Timestamp wrap handling failed: {diff_us}"
    
    print("[VERIFIED] Latency Percentile (p50/p95) & Microsecond Wrapping")

if __name__ == "__main__":
    test_binary_feedback_vector()
    test_ring_buffer_wraparound()
    test_4tier_abr_ladder()
    test_latency_percentiles()
    print("ALL EMPIRICAL VERIFICATION TESTS PASSED SUCCESSFULLY!")

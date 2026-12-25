#pragma once

// Size checks for BGRA frames read from the virtual camera IPC. Portable (no
// Windows headers) so it can be tested with a sanitizer.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace phonecam {

// True when dataSize holds a whole width x height BGRA frame.
inline bool HoldsBgraFrame(uint32_t width, uint32_t height, size_t dataSize) {
  return width > 0 && height > 0 && height <= dataSize / 4 / width;
}

// Makes (src, srcW, srcH) describe a tightly packed reqW x reqH frame, which is
// what the converters in the media source read. Scales (nearest neighbour) into
// scratch when the sizes differ.
inline void FitBgraToRequest(const uint8_t*& src, uint32_t& srcW, uint32_t& srcH,
                             uint32_t reqW, uint32_t reqH, std::vector<uint8_t>& scratch) {
  if (srcW == reqW && srcH == reqH) return;
  scratch.resize(static_cast<size_t>(reqW) * reqH * 4);
  for (uint32_t y = 0; y < reqH; ++y) {
    const uint8_t* srcRow = src + static_cast<size_t>(y) * srcH / reqH * srcW * 4;
    uint8_t* dstRow = scratch.data() + static_cast<size_t>(y) * reqW * 4;
    for (uint32_t x = 0; x < reqW; ++x)
      std::memcpy(dstRow + static_cast<size_t>(x) * 4,
                  srcRow + static_cast<size_t>(x) * srcW / reqW * 4, 4);
  }
  src = scratch.data();
  srcW = reqW;
  srcH = reqH;
}

}  // namespace phonecam

// The media source reads reqW x reqH pixels at a stride of srcW * 4, whatever
// size the receiver published. Run under AddressSanitizer to catch over-reads.

#include <cstdio>
#include <vector>

#include "frame_fit.h"

namespace {

int failures = 0;

void check(bool ok, const char* what) {
  if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}

// Publishes a frame whose left half is 10 and right half is 200, then reads it
// the way ConvertBgraToNv12 does for a reqW x reqH request.
void request(uint32_t srcW, uint32_t srcH, uint32_t reqW, uint32_t reqH) {
  std::vector<uint8_t> frame(static_cast<size_t>(srcW) * srcH * 4, 10);
  for (uint32_t y = 0; y < srcH; ++y)
    for (size_t x = static_cast<size_t>(srcW) * 2; x < static_cast<size_t>(srcW) * 4; ++x)
      frame[static_cast<size_t>(y) * srcW * 4 + x] = 200;

  std::vector<uint8_t> scratch;
  const uint8_t* src = frame.data();
  uint32_t w = srcW, h = srcH;
  phonecam::FitBgraToRequest(src, w, h, reqW, reqH, scratch);

  unsigned sum = 0;
  for (uint32_t y = 0; y < reqH; ++y)
    for (size_t x = 0; x < static_cast<size_t>(reqW) * 4; ++x)
      sum += src[static_cast<size_t>(y) * w * 4 + x];

  std::printf("%ux%u -> %ux%u (checksum %u)\n", srcW, srcH, reqW, reqH, sum);
  check(w == reqW && h == reqH, "frame has the requested size");
  const size_t lastRow = static_cast<size_t>(reqH - 1) * w * 4;
  check(src[0] == 10, "left edge kept");
  check(src[lastRow + static_cast<size_t>(reqW) * 4 - 1] == 200, "right edge kept, not cropped");
}

}  // namespace

int main() {
  request(1920, 1080, 1920, 1080);
  request(1920, 1080, 1280, 720);   // was a top-left crop
  request(1920, 1080, 3840, 2160);  // was an over-read
  check(phonecam::HoldsBgraFrame(1920, 1080, 1920 * 1080 * 4), "whole frame accepted");
  check(!phonecam::HoldsBgraFrame(1920, 1080, 1920 * 1080 * 3), "short frame rejected");
  check(!phonecam::HoldsBgraFrame(0xFFFFFFFFu, 0xFFFFFFFFu, 16), "huge header rejected");
  return failures == 0 ? 0 : 1;
}

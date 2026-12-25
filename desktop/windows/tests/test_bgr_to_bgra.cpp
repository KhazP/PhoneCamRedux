// The camera sink publishes width * height * 4 bytes of whatever BgraFromBgr
// returns. Run under AddressSanitizer to catch over-reads.

#include <cstdio>
#include <cstring>
#include <vector>

#include "bgr_to_bgra.h"

int main() {
  const uint32_t width = 640, height = 360;
  std::vector<uint8_t> bgr(static_cast<size_t>(width) * height * 3);
  for (size_t i = 0; i < bgr.size(); ++i) bgr[i] = static_cast<uint8_t>(i % 251);

  std::vector<uint8_t> scratch;
  const uint8_t* bgra = phonecam::BgraFromBgr(bgr, width, height, scratch);
  if (!bgra) { std::printf("FAIL: whole frame rejected\n"); return 1; }

  // What VirtualCameraIpcWriter does with a BGRA32 plane.
  std::vector<uint8_t> slot(static_cast<size_t>(width) * height * 4);
  std::memcpy(slot.data(), bgra, slot.size());

  for (size_t pixel = 0; pixel < static_cast<size_t>(width) * height; ++pixel) {
    if (std::memcmp(&slot[pixel * 4], &bgr[pixel * 3], 3) != 0 || slot[pixel * 4 + 3] != 255) {
      std::printf("FAIL: pixel %zu is garbled\n", pixel);
      return 1;
    }
  }

  if (phonecam::BgraFromBgr(bgr, width, height + 1, scratch) != nullptr) {
    std::printf("FAIL: short frame accepted\n");
    return 1;
  }
  return 0;
}

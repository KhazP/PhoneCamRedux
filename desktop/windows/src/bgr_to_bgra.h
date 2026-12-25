#pragma once

// The software decode path carries BGR24 (the preview and snapshots want it);
// the virtual camera IPC carries BGRA32. Portable so it can be tested with a
// sanitizer.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace phonecam {

// Returns a tightly packed width x height BGRA frame, or nullptr when bgr is too
// small. The pointer is into scratch.
inline const uint8_t* BgraFromBgr(const std::vector<uint8_t>& bgr, uint32_t width, uint32_t height,
                                  std::vector<uint8_t>& scratch) {
  if (width == 0 || height == 0 || height > bgr.size() / 3 / width) return nullptr;
  const size_t pixels = static_cast<size_t>(width) * height;
  scratch.resize(pixels * 4);
  for (size_t i = 0; i < pixels; ++i) {
    scratch[i * 4 + 0] = bgr[i * 3 + 0];
    scratch[i * 4 + 1] = bgr[i * 3 + 1];
    scratch[i * 4 + 2] = bgr[i * 3 + 2];
    scratch[i * 4 + 3] = 255;
  }
  return scratch.data();
}

}  // namespace phonecam

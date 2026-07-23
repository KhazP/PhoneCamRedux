// ipc_test_source.cpp
//
// Standalone IPC test-pattern publisher. Writes identifiable, animated BGRA32
// frames into the same shared-memory ring the real receiver uses
// (VirtualCameraIpcWriter), so the full pipeline
//   IPC ring -> MF virtual-camera source -> Frame Server -> consumer/verifier
// can be validated WITHOUT a phone or the network transport.
//
// The pattern is deliberately NOT the source's offline placeholder:
//  - a moving checkerboard (every frame's hash changes)
//  - a horizontal bar whose position encodes the frame sequence
//  - fixed known-colour corner markers (skew / crop detection)
//
// NOTE: the ring lives in the Global\ kernel namespace so the Session-0 Frame
// Server can read it. Creating Global\ objects requires SeCreateGlobalPrivilege,
// which standard users lack -- run this from an ELEVATED shell (same as the real
// receiver must be, until the source-side creates the mapping).

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "../src/virtual_camera_ipc.h"

static volatile bool g_running = true;
static BOOL WINAPI ctrlHandler(DWORD) { g_running = false; return TRUE; }

int main(int argc, char* argv[]) {
  uint32_t width = 1920, height = 1080, fps = 30, durationSec = 0;  // duration 0 = run until Ctrl+C
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto next = [&](uint32_t& out) { if (i + 1 < argc) out = static_cast<uint32_t>(std::stoul(argv[++i])); };
    if (a == "--width") next(width);
    else if (a == "--height") next(height);
    else if (a == "--fps") next(fps);
    else if (a == "--duration") next(durationSec);
  }
  if (fps == 0) fps = 30;

  SetConsoleCtrlHandler(ctrlHandler, TRUE);

  phonecam::VirtualCameraIpcWriter writer;
  if (!writer.open()) {
    std::fprintf(stderr,
        "[ipc-test-source] FAILED to open shared memory. Run elevated (Global\\ namespace "
        "needs SeCreateGlobalPrivilege).\n");
    return 1;
  }

  std::printf("[ipc-test-source] Publishing %ux%u @ %u fps test pattern (BGRA32). Ctrl+C to stop.\n",
              width, height, fps);

  std::vector<uint8_t> frame(static_cast<size_t>(width) * height * 4);
  const uint32_t stride = width * 4;
  const uint32_t size = width * height * 4;
  const int64_t frameDurationHns = 10000000LL / static_cast<int64_t>(fps);

  uint64_t seq = 0;
  const auto start = std::chrono::steady_clock::now();

  while (g_running) {
    const uint32_t phase = static_cast<uint32_t>(seq);
    // Bar position encodes the sequence: sweeps left->right, wrapping.
    const uint32_t barX = (phase * 8) % width;
    const uint32_t checker = 64;  // checker cell size in px

    for (uint32_t y = 0; y < height; ++y) {
      uint8_t* row = frame.data() + static_cast<size_t>(y) * stride;
      for (uint32_t x = 0; x < width; ++x) {
        uint8_t b, g, r;
        // Moving checkerboard.
        bool cell = (((x + phase) / checker) + (y / checker)) & 1;
        b = cell ? 40 : 200;
        g = cell ? 90 : 140;
        r = cell ? 160 : 60;
        // Moving vertical bar (bright cyan) whose X encodes the sequence.
        if (x >= barX && x < barX + 24) { b = 255; g = 255; r = 0; }
        uint8_t* px = row + static_cast<size_t>(x) * 4;
        px[0] = b; px[1] = g; px[2] = r; px[3] = 255;
      }
    }
    // Fixed known-colour corner markers (32x32): TL red, TR green, BL blue, BR white.
    auto marker = [&](uint32_t x0, uint32_t y0, uint8_t b, uint8_t g, uint8_t r) {
      for (uint32_t y = y0; y < y0 + 32 && y < height; ++y)
        for (uint32_t x = x0; x < x0 + 32 && x < width; ++x) {
          uint8_t* px = frame.data() + static_cast<size_t>(y) * stride + static_cast<size_t>(x) * 4;
          px[0] = b; px[1] = g; px[2] = r; px[3] = 255;
        }
    };
    marker(0, 0, 0, 0, 255);                        // TL red
    marker(width - 32, 0, 0, 255, 0);               // TR green
    marker(0, height - 32, 255, 0, 0);              // BL blue
    marker(width - 32, height - 32, 255, 255, 255); // BR white

    const int64_t tsHns = std::chrono::duration_cast<std::chrono::duration<int64_t, std::ratio<1, 10000000>>>(
                              std::chrono::steady_clock::now().time_since_epoch()).count();
    const uint8_t* planes[4] = { frame.data(), nullptr, nullptr, nullptr };
    uint32_t strides[4] = { stride, 0, 0, 0 };
    uint32_t sizes[4] = { size, 0, 0, 0 };
    writer.writeFrameEx(width, height, phonecam::IpcPixelFormat::BGRA32, fps, 1, 1,
                        strides, sizes, planes, seq, tsHns);

    if (seq % fps == 0) {
      std::printf("[ipc-test-source] published seq=%llu barX=%u\n",
                  static_cast<unsigned long long>(seq), barX);
    }
    ++seq;

    if (durationSec > 0 &&
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count() >=
            static_cast<long long>(durationSec)) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::nanoseconds(frameDurationHns * 100));
  }

  writer.markOffline();
  writer.close();
  std::printf("[ipc-test-source] stopped after %llu frames.\n", static_cast<unsigned long long>(seq));
  return 0;
}

// (local, 22 Dec 2026) Where the performance overlay times a frame: the later of its hand-over to the display and its
// GPU finish less one display refresh. Only the GPU's lateness beyond a refresh moves a frame, with no jump where
// that starts (round 4: switching to the whole GPU finish past a refresh made false 15+ and under-7 ms frames at
// Hyroom). Used by the renderer (gfx/deko/backend.cpp shown_frames) and the PC test (tools/switch/perf_rating_test.cpp).
#pragma once
#include <cstdint>

namespace perf_overlay {
constexpr uint64_t shown_time_ns(uint64_t handed_ns, uint64_t gpu_done_ns, uint64_t refresh_ns) {
    return gpu_done_ns > handed_ns + refresh_ns ? gpu_done_ns - refresh_ns : handed_ns;
}
}  // namespace perf_overlay

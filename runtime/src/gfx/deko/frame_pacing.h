// SwitchWakerHD (issue #23): frame pacing against the display's real vblanks (frame_pacing.cpp).
// Measurement: how many vblanks each presented frame stayed on screen (modelled from when the GPU finished it),
// and the intervals between presents (the 5 s '[dk] pacing' line).
// Pacing mode (WWHD_DK_PACING=n at boot, debug command "pacing [0|1]"):
//   0: swap interval 1 (the behaviour before #23)
//   1 (the default): the swapchain's swap interval follows the game's (2 at 30 fps; 1 with frame interpolation /
//      true 60)
#pragma once
#include <deko3d.h>

#include <cstdint>
#include <string>

namespace frame_pacing {
void start();                                    // after the device: the vblank thread and the report memory
void on_present(DkCmdBuf cmd, uint64_t frame);  // render thread, recording the present pass (before its fence)
void on_flip();                                  // render thread: the frame handed to the display (intervals)
uint32_t swap_interval();                        // the swap interval the swapchain should have now
void set_interval(uint32_t interval);            // the swapchain's interval now (for the statistics' model)
std::string report();                            // the 5 s statistics
// (this fork, 2026-12-21) the present intervals since the start, by the 5 s line's buckets (their 6 upper edges in
// ms), for the performance overlay's Developer level to take differences of; render thread
struct PresentTotals {
    uint64_t buckets[7] = {};
    double sum = 0, sumSq = 0;
    uint64_t n = 0;
};
const PresentTotals& present_totals();
const double* present_edges_ms();
int mode();
void set_mode(int m);
// (local, 22 Dec 2026) when the GPU finished frame `frame`'s present pass, in now_ns()'s units (the GPU writes each
// frame's number and timestamp into a ring of 64 at the end of its present pass): false while it has not, or once its
// place in the ring was taken by a later frame
bool gpu_done_ns(uint64_t frame, uint64_t* ns);
}  // namespace frame_pacing

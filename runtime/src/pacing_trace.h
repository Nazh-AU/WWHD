// (local, 22 Dec 2026) the pacing log: a line per game pass, step start, flip and present while on, to find why a
// game-logic frame comes late (Windfall at the 120 setting, handheld). Log only: nothing here changes the pacer.
// Off at every start; the Dev tab's "Pacing log (every frame)" and the debug command "pacelog 0|1" turn it on.
// Lines (steady clock, ms):
//   [pace] S <now> slot <slot> start <start> prev <previous start> <how>  a step's logic pass begins: its slot on the
//        virtual vsync (0: none), when the step counts as started, and how (W waited for its slot, K kept the
//        schedule, L late: a new schedule, N no slot: a new one; 0-9 skipped to the record pass after that phase,
//        D dropped the rest of the step)
//   [pace] P <now> <L|h><phase>/<frames> prev <ms> slept <ms>  a pass begins (L logic, h in-between or record): the
//        previous pass's own time and the sleep before this one
//   [pace] F <now> swap <t> due <t> tick <due>/<at> <0|1 in-between> g<granule>  a flip executed (gx2_core.cpp)
//   [pace] R <frame> <now> gpu_behind <0|1>  the render thread presents a frame (backend.cpp)
//   [pace] D <now> due <t>  a held frame handed to the display (backend.cpp)
//   [pace] G <frame> handed <t> gpu <t> ready <t>  a frame handed to the display (dkQueuePresentImage, the renderer's
//        now_ns in ms), when the GPU finished it (0: not known), and where the performance overlay times it: the
//        later of the hand-over and the GPU finish less one display refresh (backend.cpp shown_frames). Its own clock:
//        compare G times with each other only
#pragma once
#include <atomic>
#include <chrono>

namespace pacing_trace {
inline std::atomic<bool> g_on{false};
inline bool on() { return g_on.load(std::memory_order_relaxed); }
inline void set(bool v) { g_on.store(v, std::memory_order_relaxed); }
inline double ms(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(t.time_since_epoch()).count();
}
inline double now_ms() { return ms(std::chrono::steady_clock::now()); }
}  // namespace pacing_trace

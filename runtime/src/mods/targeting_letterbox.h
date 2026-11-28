#pragma once
#include <cstdint>

namespace mods::targeting_letterbox {
struct Context {
    uint32_t size, mode;
    bool event, scripted, minigame, target, normal_write;
    bool attention = false;  // (local) the attention system is targeting (L held: lock state 1 or 2)
};
constexpr bool suppress(bool enabled, const Context& c) {
    return !enabled && c.size == 1 && c.mode == 2 && !c.event && !c.scripted && !c.minigame &&
           c.target && c.normal_write;
}
// (local) Letterbox off for any targeting, not only a locked-on target: camera mode 1 (L held, nothing or someone
// non-hostile in front) and mode 2 (lock-on), whenever the trim came from normal play's own targeting write
// (normal_write: that write's provenance, kept until another write replaces it). Cutscenes, scripted and forced trims,
// minigames and events keep their bars.
// The camera mode is not checked here: moving the camera with the right stick while targeting switches it to another
// mode (7 or above in the 2026-11-25 test) with the targeting trim still in place, and the bars came back there. The
// provenance (normal_write) is what ties the trim to targeting: it starts at the targeting write (modes 1 and 2) and
// ends when the trim stops being Vista or an explicit or event trim replaces it (targeting_letterbox.cpp). Or the
// attention system is targeting right now: locking on while the right stick moves the camera (mode 12) sets the trim
// without the targeting write (2026-11-25 test), and the bars came back there.
// Camera mode 12 is the right-stick camera while targeting: L held with nothing targeted while it moves sets the Vista
// trim with neither the targeting write nor a lock (lock state 0), and the bars came back there too (2026-11-25).
// (local) In a minigame the bars go only while the attention system is targeting (L held): Orca's sword training
// kept them (2026-11-25 report). A minigame's own trims without L held keep their bars.
constexpr bool targeting_bars(const Context& c) {
    return !c.event && !c.scripted && (!c.minigame || c.attention) && (c.normal_write || c.attention || c.mode == 12);
}
constexpr bool suppress_any_target(bool enabled, const Context& c) {
    return !enabled && c.size == 1 && targeting_bars(c);
}
}

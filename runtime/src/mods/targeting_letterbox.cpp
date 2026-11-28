// Targeting trim shares its table write with camera modes 1 and 3. Record provenance
// there, then change only the Vista height operand in CalcTrimSize. Scripted trim,
// forced trim and all other modes continue through the original instructions.
#include "mods.h"
#include "targeting_letterbox.h"
#include "runtime.h"
#include "guest_addr.h"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <vector>

extern "C" void f_02515280_orig(Cpu*);
extern "C" void f_024FBF9C_orig(Cpu*);

namespace {
std::atomic<bool> enabled{[]{const char* e = std::getenv("WWHD_TARGET_LETTERBOX"); return !e || std::atoi(e) != 0;}()};
uint32_t normal_camera = 0;
uint64_t normal_step = ~0ull;
// (local) the camera whose trim normal play's targeting write set last (modes 1 and 2, size 1), kept until another
// write replaces it: an explicit or event trim, or the same table write with another size. (normal_camera above holds
// only within the step of that write, and the trim is not written again every step while targeting continues.)
uint32_t targeting_trim_camera = 0;
uint32_t g_trim_camera = 0;  // (local) the camera of the last trim calculation
mods::targeting_letterbox::Context context(uint32_t camera) {
    const uint32_t play = GD(0x1046F0B0);
    const uint32_t attention = play + 0x5804;
    const uint8_t lock_state = ld8(attention + 0x18);
    const uint32_t target = ld32(camera + 0x12C);
    const uint32_t count = ld32(attention + 0xD4), index = ld32(attention + 0xD8);
    const uint32_t selected_pid = count <= 8 && index < count
        ? ld32(attention + 0x54 + index * 16 + 12) : UINT32_MAX;
    // Mode 2 also follows a returning boomerang or a forced camera target. Require
    // the actual selected lock-on actor, not just a non-null camera target and
    // state 2 (whose native LockonTruth additionally requires a live target).
    const bool selected = target && (lock_state == 1 || lock_state == 2) &&
        selected_pid != UINT32_MAX && selected_pid == ld32(target + 4);
    return {ld32(camera + 0x600), ld32(camera + 0x13C),
            ld8(play + 0x5292) != 0,
            ld32(play + 0x52E4) != 0 || (ld32(camera + 0x510) & 0x20000000u) != 0,
            ld8(play + 0x5CEA) != 0,
            selected,
            targeting_trim_camera == camera,  // (local: the provenance kept, was normal_camera within its step)
            lock_state == 1 || lock_state == 2};  // (local) targeting now
}
}
namespace mods {
bool letterbox_while_targeting() { return enabled.load(std::memory_order_relaxed); }
void set_letterbox_while_targeting(bool on) { enabled.store(on, std::memory_order_relaxed); }
// (local) The camera's own sound for the letterbox shift (heard when the right stick moves the camera while targeting)
// is muted with the bars: the sound the trim code starts at 024FF014 (through an mDoAud start wrapper, interp.cpp),
// whenever the same rule that removes the bars holds (targeting_letterbox.h targeting_bars) and the bars are off.
bool letterbox_mute_se(int fn, Cpu* c) {
    if (fn == 0 || letterbox_while_targeting() || !g_trim_camera) return false;
    // the camera's letterbox shift sound only (its call in the trim code); everything else plays
    if (c->lr - 4 != GC(0x024FF014)) return false;
    return targeting_letterbox::targeting_bars(context(g_trim_camera));
}
}
using namespace mods;
namespace {
// Headless integration aid, matching the other timed camera/input test controls.
void test_toggle() {
    struct Toggle { double at; bool on; };
    static const auto toggles = [] {
        std::vector<Toggle> result;
        const char* e = std::getenv("WWHD_TEST_TARGET_LETTERBOX");
        while (e && *e) {
            double at; int on, n = 0;
            if (std::sscanf(e, "%lf:%d%n", &at, &on, &n) != 2 || (on != 0 && on != 1)) break;
            result.push_back({at, on != 0}); e += n;
            if (*e != ',') break;
            ++e;
        }
        return result;
    }();
    static size_t next = 0;
    while (next < toggles.size() && game_time() >= toggles[next].at) {
        set_letterbox_while_targeting(toggles[next].on);
        trace("trim toggle: time %.6f enabled %u", game_time(), toggles[next].on);
        ++next;
    }
}
}
// Explicit scripted trim requests and normal-play default trim are separate paths.
// Keep the original calls and their register/memory results intact while measuring.
extern "C" void hook_02515280(Cpu* c) {
    normal_camera = 0;
    if (c->r[3] == targeting_trim_camera) targeting_trim_camera = 0;  // (local) a scripted trim replaces it
    if (trace_on() && c->r[4] == 1) {
        const uint32_t camera = c->r[3];
        trace("trim explicit: caller %08X camera %08X mode %u event %u target %08X height %.6f",
              c->lr - 4, camera, ld32(camera + 0x13C), ld8(GD(0x1046F0B0) + 0x5292),
              ld32(camera + 0x12C), ldf32(camera + 0x5FC));
    }
    f_02515280_orig(c);
}
extern "C" void hook_024FBF9C(Cpu* c) {
    test_toggle();
    normal_camera = 0;
    const uint32_t camera = c->r[3];
    const uint32_t caller = c->lr - 4;
    const int32_t force = static_cast<int32_t>(ld32(camera + 0x604));
    f_024FBF9C_orig(c);
    if (trace_on()) {
        trace("trim default: caller %08X camera %08X mode %u event %u target %08X force %d size %u height %.6f",
              caller, camera, ld32(camera + 0x13C), ld8(GD(0x1046F0B0) + 0x5292),
              ld32(camera + 0x12C), force, ld32(camera + 0x600), ldf32(camera + 0x5FC));
    }
}

extern "C" void site_024FF8C0(Cpu* c) {
    g_trim_camera = c->r[31];  // (local) the camera whose trim is computed (letterbox_mute_se)
    // (local) the trim is no longer Vista: targeting is over, and its provenance ends (suppress_any_target)
    if (c->r[31] == targeting_trim_camera && ld32(c->r[31] + 0x600) != 1) targeting_trim_camera = 0;
    if (!trace_on()) return;
    const uint32_t camera = c->r[31];
    const auto state = context(camera);
    trace("trim calc: camera %08X mode %u event %u scripted %u minigame %u target %u normal %u size %u height %.6f",
          camera, state.mode, state.event, state.scripted, state.minigame, state.target,
          state.normal_write, state.size, ldf32(camera + 0x5FC));
}

static void event_trim(Cpu* c) {
    normal_camera = 0;
    if (c->r[31] == targeting_trim_camera) targeting_trim_camera = 0;  // (local) an event trim replaces it
    if (trace_on() && c->r[5] == 1) trace("trim event VISTA: camera %08X mode %u event %u",
        c->r[31], ld32(c->r[31] + 0x13C), ld8(GD(0x1046F0B0) + 0x5292));
}
extern "C" void site_024FF4C0(Cpu* c) { event_trim(c); }
extern "C" void site_024FF4E4(Cpu* c) { event_trim(c); }


// Immediately before the shared table-result store. The native force/player gates
// have already passed. Mode 2 is native lock-on; mode 1 is attention without a target.
extern "C" void site_024FC080(Cpu* c) {
    const uint32_t mode = ld32(c->r[31] + 0x13C);
    if (c->r[3] == 1 && mode == 2) {
        normal_camera = c->r[31];
        normal_step = step();
    }
    // (local) any targeting (mode 1: L held without a lock; mode 2: lock-on) setting the Vista trim; another size from
    // the same write ends it
    if (c->r[3] == 1 && (mode == 1 || mode == 2)) targeting_trim_camera = c->r[31];
    else if (c->r[31] == targeting_trim_camera) targeting_trim_camera = 0;
}
// Before Vista target - old height. Default-on does not change a guest register or byte.
extern "C" void site_024FF980(Cpu* c) {
    const uint32_t camera = c->r[31];
    const auto state = context(camera);
    // (local) any targeting, not only a locked-on target (targeting_letterbox.h suppress_any_target)
    const bool suppressed = targeting_letterbox::suppress_any_target(letterbox_while_targeting(), state);
    if (suppressed) {
        c->f[11].ps0 = c->f[11].ps1 = 0.0;
    }
    // (local) the bars stay while it looks like targeting: say why, once per change (event, scripted or minigame)
    if (!letterbox_while_targeting() && state.size == 1 && !suppressed &&
        (state.normal_write || state.attention || state.mode == 12)) {
        static uint32_t last = ~0u;
        const uint32_t why = state.event | state.scripted << 1 | state.minigame << 2 | state.attention << 3 |
                             (state.mode & 0xFF) << 8;
        if (why != last) {
            last = why;
            LOG("[letterbox] bars kept while targeting: event %u scripted %u minigame %u attention %u mode %u",
                state.event, state.scripted, state.minigame, state.attention, state.mode);
        }
    }
    if (trace_on()) trace("trim vista: camera %08X mode %u event %u scripted %u target %u normal %u suppressed %u height %.6f",
        camera, state.mode, state.event, state.scripted, state.target, state.normal_write, suppressed,
        ldf32(camera + 0x5FC));
    normal_camera = 0;
}

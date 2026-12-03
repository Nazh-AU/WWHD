// (this fork) minus_map_switch.h. The in-game UI (sIngameUi, hdIngameUi_c*): its state machine's current state at
// +0x18 (descriptor at +8), else the pending one at +0x14 (as game_settings_page.cpp reads it); the menu states
// l_ingameToMenuState, l_ingameMenuState and the subwindow state. The menu switches tabs itself
// (hdIngameUi_c::changeActiveScreen): with no tab button selected it goes to the tab at +0x228.
// The menu opens on its current tab (+0x224, Items: the game sets both back to 0 when it closes): its opening
// (l_ingameToMenuState) starts the Items screen's appear animation when that tab is Items, and the switch to the tab
// at +0x228 came only after, so Items showed for a moment while it closed. When the tap is taken (still in play) the
// game's own tab switch (changeActiveScreen, 02714000) is called with +0x228 = MAP: it closes Items, opens MAP and
// sets +0x224, so the menu opens on MAP. When that cannot be done (a tab button selected) the game switches after
// its opening as before; when the menu then does not open (a cutscene), the switch goes back to Items.
// Leaving Items plays its slide-out (still running when the menu is first drawn); that is run to its end at once.
// The game's tab is put back only when the menu has fully closed (back in Play, where the screens are not drawn).
// ZL / ZR in the open menu step through the tabs (tab_frame below).
// debug: WWHD_MINUS_MAP_TRACE=1 logs the state and the tab each frame while a request is being served.
#include "minus_map_switch.h"

#include <atomic>
#include <cstdlib>

#include "guest_addr.h"
#include "../runtime.h"

namespace minus_map {
namespace {
constexpr uint32_t kUiPending = 0x14, kUiCurrent = 0x18, kUiActiveTab = 0x224, kUiTransitionTab = 0x228, kTabMap = 1;
constexpr uint32_t kUiMenuButtons = 0x184, kButtonsSelected = 0x60;  // hdMenuButtons::mSelected (reset every frame)
constexpr int kOpenFrames = 30;  // the menu did not open within this many frames (a talk, a cutscene): give up
std::atomic<bool> g_request{false};
uint32_t g_saved = ~0u;  // the tab the game had, until it is put back
int g_frames = 0;
bool g_opened = false;
bool g_switched = false;  // the tab switch was tried on the opening's first frame

bool object(uint32_t p, uint32_t size) { return (p & 3) == 0 && p >= mem::kMem2Start && p <= mem::kMem2End - size; }
uint32_t descriptor(uint32_t ui) {
    const uint32_t cur = ld32(ui + kUiCurrent);
    return object(cur, 12) ? ld32(cur + 8) : ld32(ui + kUiPending);
}
bool menu(uint32_t d) {
    static const uint32_t to_menu = GD(0x1049EC84), in_menu = GD(0x1049ECB0), sub = GD(0x1049ECDC);
    return d == to_menu || d == in_menu || d == sub;
}
// The menu's screens that slide out when left: Items (+0x17C) and Bottles (+0x180); MAP (+0x218) is where the tap
// goes. Each keeps its current state descriptor at +0x14 (its state machine at +0x10); a descriptor holds the
// state's init / execute / finalize as {delta 16, index 16, function or table offset}, index 0xFFFF = a plain
// function, else an entry (8 bytes: delta, function) of the table at that offset in the object.
constexpr uint32_t kUiItems = 0x17C, kUiBottles = 0x180, kScreenState = 0x14;
constexpr int kMaxSteps = 120;
uint32_t screen_state(uint32_t screen) { return object(screen, 0x18) ? ld32(screen + kScreenState) : 0; }
// the execute function of the state `d` of `screen`, 0 if it cannot be read
uint32_t state_execute(uint32_t screen, uint32_t d) {
    const uint32_t ptmf = ld32(d + 0x14), arg = ld32(d + 0x18);
    if ((ptmf >> 16) != 0) return 0;  // a this-adjustment: not used by these states
    if ((ptmf & 0xFFFF) == 0xFFFF) return arg;
    if (arg > 0x40) return 0;
    const uint32_t vt = ld32(screen + arg), slot = vt + (ptmf & 0xFFFF) * 8;
    return object(slot, 8) ? ld32(slot + 4) : 0;
}
// the screen left by a tab switch plays its slide-out (OutAll, ~14 frames), still running when the menu is first
// drawn: the flash. Its step (the state's execute: the animation done? then the layout's update) runs here until
// it reaches its hidden state, so the menu opens with it already out. Returns the steps run.
int finish_slide_out(Cpu* c, uint32_t screen, uint32_t out_all) {
    int steps = 0;
    while (steps < kMaxSteps && screen_state(screen) == out_all) {
        const uint32_t fn = state_execute(screen, out_all);
        if (!fn) break;
        guest_call(c, fn, {screen});
        steps++;
    }
    return steps;
}
bool trace() {
    static const bool on = std::getenv("WWHD_MINUS_MAP_TRACE") != nullptr;
    return on;
}

// the game's tab switch to `tab` (above); the guest registers are put back after the call, as controller_reapply.cpp
// does at this boundary. False when it cannot run (a tab button selected: the game would go to that one).
bool switch_to(Cpu* c, uint32_t ui, uint32_t tab) {
    const uint32_t buttons = ld32(ui + kUiMenuButtons);
    if (!object(buttons, 0x64) || ld32(buttons + kButtonsSelected) <= 2) return false;
    static const uint32_t kChangeActiveScreen = GC(0x02714000);
    st32(ui + kUiTransitionTab, tab);
    const uint32_t from = ld32(ui + kUiActiveTab);
    const Cpu saved = *c;
    guest_call(c, kChangeActiveScreen, {ui});
    // the screen left (Items or Bottles) is out at once (finish_slide_out)
    static const uint32_t kItemsOutAll = GD(0x10496F50), kBottlesOutAll = GD(0x10497708);
    if (from == 0 || from == 2) {
        const uint32_t screen = ld32(ui + (from == 0 ? kUiItems : kUiBottles));
        const uint32_t out_all = from == 0 ? kItemsOutAll : kBottlesOutAll;
        const int steps = finish_slide_out(c, screen, out_all);
        if (steps) LOG("[minus] map: the %s slide-out finished at once (%d steps, %s)", from == 0 ? "Items" : "Bottles",
                       steps, screen_state(screen) == out_all ? "still sliding" : "now hidden");
    }
    const uint32_t core = c->core;
    void* const thread = c->thread;
    *c = saved;
    c->core = core;
    c->thread = thread;
    return ld32(ui + kUiActiveTab) == tab;
}

// ZL / ZR: the previous / next tab while the menu is open (its Menu state: not opening or closing, no subwindow such
// as an item's Info), no tab switch already under way (+0x224 = +0x228) and no tab button chosen this frame. The
// tab at +0x228 is the game's own switch (its execute calls changeActiveScreen every frame): the screen left slides
// out and the new one in, as with the tab buttons. A press made outside the menu is dropped on the next frame.
std::atomic<int> g_tab_step{0};
void tab_frame(uint32_t ui, uint32_t d) {
    const int step = g_tab_step.exchange(0, std::memory_order_relaxed);
    if (!step) return;
    static const uint32_t kInMenu = GD(0x1049ECB0);
    if (d != kInMenu) return;
    const uint32_t tab = ld32(ui + kUiActiveTab), buttons = ld32(ui + kUiMenuButtons);
    if (tab > 2 || ld32(ui + kUiTransitionTab) != tab) return;
    if (!object(buttons, 0x64) || ld32(buttons + kButtonsSelected) <= 2) return;
    const uint32_t next = uint32_t((int(tab) + step + 3) % 3);
    st32(ui + kUiTransitionTab, next);
    LOG("[menu] %s: tab %u -> %u (screens: items %08X, map %08X, bottles %08X)", step < 0 ? "ZL" : "ZR", tab, next,
        screen_state(ld32(ui + kUiItems)), screen_state(ld32(ui + 0x218)), screen_state(ld32(ui + kUiBottles)));
}
}  // namespace

void request() { g_request.store(true, std::memory_order_relaxed); }
void tab_request(int step) { g_tab_step.store(step < 0 ? -1 : 1, std::memory_order_relaxed); }

void frame(Cpu* c) {
    static const uint32_t kIngameUi = GD(0x101F8344), kToMenu = GD(0x1049EC84), kPlay = GD(0x1049EC00);
    const uint32_t ui = ld32(kIngameUi);
    const bool ok = object(ui, 0x24C);
    if (ok) tab_frame(ui, descriptor(ui));
    else g_tab_step.store(0, std::memory_order_relaxed);
    if (g_request.exchange(false, std::memory_order_relaxed) && ok && g_saved == ~0u && !menu(descriptor(ui))) {
        g_saved = ld32(ui + kUiTransitionTab), g_frames = 0, g_opened = false, g_switched = false;
        LOG("[minus] map: the menu opens on its MAP tab (the game's tab was %u)", g_saved);
        if (ld32(ui + kUiActiveTab) != kTabMap) {
            g_switched = switch_to(c, ui, kTabMap);
            LOG("[minus] map: %s", g_switched ? "MAP made the current tab before the menu opens"
                                              : "the tab switch could not run (a tab button selected): MAP follows the opening");
        }
    }
    if (g_saved == ~0u) return;
    if (!ok) {  // the in-game UI went away (a stage change): nothing to put back
        g_saved = ~0u;
        return;
    }
    const uint32_t d = descriptor(ui);
    if (menu(d)) g_opened = true;
    if (trace()) {
        LOG("[minus] frame %d: state %08X, tab %u, now %u, items %08X, bottles %08X", g_frames, d, ld32(ui + kUiTransitionTab),
            ld32(ui + kUiActiveTab), screen_state(ld32(ui + kUiItems)), screen_state(ld32(ui + kUiBottles)));
    }
    // written until the menu is open, in case its opening sets the tab itself
    if (!g_opened || d == kToMenu) st32(ui + kUiTransitionTab, kTabMap);
    g_frames++;
    // put back once the menu is fully closed (Play): the game's execute switches to the tab at +0x228 whenever it
    // differs (changeActiveScreen, every frame), so during its closing (ToPlay) the old tab would slide in
    if ((g_opened && d == kPlay) || (!g_opened && g_frames >= kOpenFrames)) {
        // the menu did not open: Items made the current tab again (closed, the game does that itself)
        if (!g_opened && g_switched && ld32(ui + kUiActiveTab) == kTabMap && g_saved != kTabMap &&
            !switch_to(c, ui, g_saved))
            LOG("[minus] map: the tab could not be switched back (the menu opens on MAP once more)");
        st32(ui + kUiTransitionTab, g_saved);
        LOG("[minus] map: %s; the game's tab %u put back", g_opened ? "the menu closed" : "the menu did not open", g_saved);
        g_saved = ~0u;
    }
}
}  // namespace minus_map

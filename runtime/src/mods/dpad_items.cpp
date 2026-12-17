// SPDX-License-Identifier: MPL-2.0
// (this fork, 2026-12-17) D-pad items' runtime (dpad_items.h has the rules and the game's side): the d-pad in the
// game's pad reads (VPADRead, or KPADReadEx in Pro Controller mode), the press handed to the game's fourth item
// button after its own read (setStickData 023F32E4, hook shared with quick_use.cpp), the two button-3 answers
// (itemButton 023E8C74, the boomerang's release at 023EB548), the Items screen's L + direction
// (getSelectedItemValue 0268F420), the keys per Quest Log in the settings, and the d-pad's items drawn through
// the host HUD (guest_hud.h, as the item ring and Quick songs).
//
// Option: the Mods tab's "D-pad items" (settings mod.dpad-items.enabled; WWHD_MOD_DPAD_ITEMS=0/1 for tests); on by
// default (the owner, 17 Dec; AGENTS.md). Off: none of this runs and the game's d-pad is as it was.
// WWHD_DPAD_ITEMS_LOG=1 logs every press, assignment and button-3 answer ("[dpad-items] ...").
#include "dpad_items.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <chrono>

#include "context_buttons.h"
#include "dpad_art.h"
#include "game_layouts.h"
#include "game_look.h"
#include "story_notebook_game.h"
#include "fast_forward.h"
#include "game_settings_page.h"
#include "guest_addr.h"
#include "guest_hud.h"
#include "item_ring_icons.h"
#include "mods.h"
#include "msbt_text.h"
#include "packages.h"
#include "play_context.h"
#include "runtime.h"
#include "story_bag.h"
#include "../shared_patch.h"
#include "story_notebook.h"
#include "story_notebook_page.h"  // menu_screen, fit_to_screen
#include "../input.h"
#include "../screen_mode.h"
#include "../menu_i18n.h"
#include "../overlay/hostui.h"
#include "../overlay/overlay.h"

extern "C" void f_023E8C74_orig(Cpu*);
extern "C" void f_0268F420_orig(Cpu*);
extern "C" void f_025BAC50_orig(Cpu*);
extern "C" void f_02632754_orig(Cpu*);
extern "C" void f_025B6DA0_orig(Cpu*);
extern "C" void f_025B6AB0_orig(Cpu*);
extern "C" void f_025B7278_orig(Cpu*);
extern "C" void f_025B6F14_orig(Cpu*);
extern "C" void f_025B6638_orig(Cpu*);
extern "C" void f_025B6994_orig(Cpu*);
extern "C" void f_025B58C0_orig(Cpu*);
extern "C" void f_02714B0C_orig(Cpu*);
extern "C" void f_0263198C_orig(Cpu*);
extern "C" void f_026315AC_orig(Cpu*);
extern "C" void f_0268DECC_orig(Cpu*);
extern "C" void f_02632BBC_orig(Cpu*);
extern "C" void f_02615ED0_orig(Cpu*);

namespace mods {
namespace {
using namespace dpad;
namespace hud = guestmods::hud;
constexpr const char* kOwner = "dpad-items";

std::atomic<bool> g_on{[] {
    const char* e = std::getenv("WWHD_MOD_DPAD_ITEMS");
    return !e || std::atoi(e) != 0;
}()};
bool log_on() {
    static const bool on = [] {
        const char* e = std::getenv("WWHD_DPAD_ITEMS_LOG");
        return e && *e && *e != '0';
    }();
    return on;
}

// ---- the game (USA addresses through GD / GC) ----
const uint32_t kGameInfo = GD(0x1046F0B0);
const uint32_t kSaveInfoPtr = GD(0x101F84DC);  // *this: the save info (dSv_info_c); + 0x20 dSv_player_c
constexpr uint32_t kPlayer = 0x5B2C;           // gameInfo: mPlayerInfo[0].mpPlayer (Link)
constexpr uint32_t kPlaySelect = 0x5BBB;       // gameInfo: play mSelectItem[5] (item numbers)
constexpr uint32_t kButtonMode = 0x5BCC;       // gameInfo: play mButtonMode (setStickData 023F35C8)
constexpr uint32_t kSaveSelect = 0x29;         // save info: select_item[5] (keys)
constexpr uint32_t kDataNum = 0x20 + 0x1290;   // save info: dSv_info_c::mDataNum, the Quest Log played (player_name.cpp)
constexpr uint32_t kReadyItemBtn = 0x68D9, kItemTrigger = 0x690D, kItemButton = 0x690E, kTinkleHover = 0x699C;
constexpr uint32_t kLinkSize = 0x8284;
constexpr uint8_t kFourthTrigger = 0x80, kFourthModeBit = 0x40, kFourthButton = 3;
constexpr uint32_t kRReleaseBit = 0x4000;      // the sead pad's R in its release word (023EB510's button-3 test)
// the in-game UI (minus_map_switch.cpp): hdIngameUi_c, its state descriptor, the active tab (0 Items)
const uint32_t kIngameUi = GD(0x101F8344);
constexpr uint32_t kUiPending = 0x14, kUiCurrent = 0x18, kUiActiveTab = 0x224, kTabItems = 0;
// the Items screen's X / Y / R strip (story_item_buttons.cpp): hdMenuMain_c's child 0x2D, refreshItems
constexpr uint32_t kChildren = 0x48, kMenuStrip = 0x2D;
const uint32_t kStripRefresh = GC(0x0266FDC8);

bool guest(uint32_t p, uint32_t size) { return (p & 3) == 0 && p >= mem::kMem2Start && p <= mem::kMem2End - size; }
uint32_t save_info() {
    const uint32_t s = ld32(kSaveInfoPtr);
    return guest(s, kDataNum + 4) ? s : 0;
}
struct GuestMem {
    uint8_t u8(uint32_t a) const { return ld8(a); }
};
uint8_t item_now(uint32_t info, uint8_t key) {
    return info && key != kNone ? item_of_key(GuestMem{}, info + 0x20, key) : kNone;
}
// the menu's tab when the menu has the controller: its state is "in the menu" and none of the port's pages over it
// (the settings page, the story notebook, the bag's extra pages) is open; -1 otherwise (0 Items, 1 MAP)
int menu_tab_why(const char** why) {
    const uint32_t ui = ld32(kIngameUi);
    if (!guest(ui, kUiActiveTab + 4)) return *why = "no in-game UI", -1;
    // the menu, and the menu with a window over its page (a bag open, an item's Info box: 1049ECDC, read on ZeldaSW2
    // 17 Dec round 6; the d-pad's boxes went and L + direction did nothing in a bag)
    static const uint32_t in_menu = GD(0x1049ECB0), in_menu_window = GD(0x1049ECDC);
    const uint32_t cur = ld32(ui + kUiCurrent);
    const uint32_t d = guest(cur, 12) ? ld32(cur + 8) : ld32(ui + kUiPending);
    // Round 8 (the owner: closing an item's Info "replays the opening"): the game goes back to the menu through its opening
    // state (1049EC84) when a window over the page closes (r7b_session.log 1465-1470); that passage is still the menu
    // for us (the boxes and the moved prompts stay), as it is not when the menu opens from play
    static const uint32_t to_menu = GD(0x1049EC84);
    static std::atomic<uint32_t> last{0};  // the last state that was not the opening
    const bool returning = d == to_menu && (last.load() == in_menu || last.load() == in_menu_window);
    if (d != to_menu) last.store(d);
    if (d != in_menu && d != in_menu_window && !returning) return *why = "the UI's state is not the menu", -1;
    if (game_settings_page::page_open()) return *why = "the settings page", -1;
    if (story_notebook::page_open()) return *why = "the notebook page", -1;
    if (story_bag::page_open()) return *why = "the bag's extra page", -1;
    if (overlay::blocks_input()) return *why = "the overlay", -1;
    *why = "the menu";
    return int(ld32(ui + kUiActiveTab));
}
int menu_tab() {
    const char* why = "";
    const int tab = menu_tab_why(&why);
    if (log_on()) {  // (diagnostics, round 6: in a bag the L + direction lost the Items screen one frame after the arm)
        static int last = -2;
        static const char* last_why = "";
        if (tab != last || std::strcmp(why, last_why) != 0) {
            const uint32_t ui = ld32(kIngameUi);
            const uint32_t cur = guest(ui, kUiActiveTab + 4) ? ld32(ui + kUiCurrent) : 0;
            LOG("[dpad-items] menu tab %d (%s; UI state %08X, pending %08X)", tab, why,
                guest(cur, 12) ? ld32(cur + 8) : 0, guest(ui, kUiActiveTab + 4) ? ld32(ui + kUiPending) : 0);
            last = tab, last_why = why;
        }
    }
    return tab;
}
bool items_page_open() { return menu_tab() == int(kTabItems); }

// ---- state ----
std::recursive_mutex g_mu;  // the pad reads, the frame boundary and the menu hooks (game thread; recursive: a hook
                            // may run inside a game call made under it)
Menu g_menu;              // the Items screen's L + direction
int g_armed = -1;         // a direction waiting for the game's answer to the X press
int g_armed_reads = 0;
bool g_answered = false;  // the game answered for this arming
// idx: the cursor's place when the game answered (0268E99C with getSelectedItemValue's own focus argument; called with
// the menu alone it answered 0x2E, none: ZeldaSW2 17 Dec, "no flight: cursor index out of range (2E, 2E)")
struct Pending { int dir = -1; uint8_t key = kNone; uint32_t menu = 0, idx = 0x2E; } g_pending;
uint32_t g_prev_dirs = 0;
std::atomic<uint32_t> g_pressed{0};  // newly pressed directions since the last setStickData
std::atomic<uint32_t> g_held{0};
// the item we put on slot 3: its key and direction, while the save's select_item[3] still holds it
std::atomic<int> g_active_key{-1};
std::atomic<int> g_active_dir{-1};
std::atomic<bool> g_released{false};  // the active direction was let go on this step (the boomerang)
uint32_t g_prev_held_step = 0;        // setStickData's own previous step
Keys g_keys;
int g_log = -1;                       // the Quest Log the keys are of, -1 none loaded
std::atomic<uint32_t> g_blocked{0};   // directions hd-minimap has
uint64_t g_frames = 0;
std::atomic<int> g_slow_ms{0};        // (debug server: dpadslow) a pause at each pass, to film the menu's animations
std::atomic<uint32_t> g_last_menu{0}; // the Items screen's hdMenuMain_c, as getSelectedItemValue last saw it
bool g_drawn = false;
uint32_t g_screen = 0;  // the screen our list was last published on (0 TV, 1 GamePad)

std::string settings_key(int log) { return "mod.dpad-items.log" + std::to_string(log + 1); }
void store_keys();
void load_keys(int log) {
    g_keys = Keys{};
    std::string s;
    if (log >= 0 && hostui::get(settings_key(log).c_str(), s)) parse(s, g_keys);
    g_log = log;
    // one button per item (Round 6): a key also on X / Y / R (made before that rule) stays the button's, off the d-pad
    if (const uint32_t info = save_info(); info && log >= 0) {
        bool changed = false;
        for (int d = 0; d < kDirs; d++)
            for (int b = 0; b < 3 && g_keys.k[d] != kNone; b++)
                if (ld8(info + kSaveSelect + b) == g_keys.k[d]) {
                    LOG("[dpad-items] Quest Log %d: key %02X is on %c too: taken off %s", log + 1, g_keys.k[d], "XYR"[b], dir_name(d));
                    g_keys.k[d] = kNone, changed = true;
                }
        if (changed) store_keys();
    }
    if (log_on()) LOG("[dpad-items] Quest Log %d: keys %s", log + 1, format(g_keys).c_str());
}
void store_keys() {
    if (g_log >= 0) hostui::set(settings_key(g_log).c_str(), format(g_keys));
}

// hd-minimap (a code mod) may have d-pad directions as its keys: those stay its own
void refresh_blocked() {
    uint32_t blocked = 0;
    for (const auto& v : packages::list()) {
        if (v.id != "hd-minimap" || !v.active) continue;
        for (const auto& o : v.options) {
            if (o.id.rfind("key_", 0) != 0) continue;
            const std::string k = o.value.string();
            if (k == "left") blocked |= kLeft;
            if (k == "right") blocked |= kRight;
            if (k == "down") blocked |= kDown;
        }
    }
    if (blocked != g_blocked.load() && log_on()) LOG("[dpad-items] hd-minimap keeps directions %03X", blocked);
    g_blocked = blocked;
}

bool is_link(uint32_t link) { return guest(link, kLinkSize) && ld32(kGameInfo + kPlayer) == link; }
// the ready item came from our direction: Link's button is 3 and the save's slot 3 still holds our key
bool ours(uint32_t link) {
    const int k = g_active_key.load(std::memory_order_relaxed);
    if (k < 0 || !g_on.load(std::memory_order_relaxed) || !is_link(link)) return false;
    const uint32_t info = save_info();
    return info && ld8(link + kReadyItemBtn) == kFourthButton && ld8(info + kSaveSelect + 3) == uint8_t(k);
}

bool on_foot(const playctx::PlayContext& c) {
    using namespace playctx;
    return c.has(kInGame) && c.has(kLink) && c.has(kInPlay) && !in_ship(c) && !picto_mode(c) && !telescope(c) &&
           !conducting(c) && c.minigame == 0;
}

// ---- where the game draws its pieces (Pane::Draw, aspect.cpp: the drawing thread) ----
// The HUD's d-pad (Shortcut_00's CrossKeyBtn_00, the Wind Waker's picture P_Baton_00 is its child) and the Items
// screen's Y and R boxes (IconSlideArea_00's W_YDropSlide_00 / W_RDropSlide_00): their place on the TV picture as
// drawn (layout units, centre origin, y up -> TV units 1280 x 720), so the d-pad's items follow the hearts and the
// magic bar (the cross's parent N_HeartPos_01 is animated by them) and the menu's own animations.
struct Seen {
    float x = 0, y = 0, w = 0, h = 0;  // centre and size, TV units
    float fade = 0;                    // the ancestors' alpha (0..1), the pane's own left out
    float own = 0;                     // the pane's own alpha (0..1)
    uint64_t pass = 0;                 // dpad_items_service's pass it was seen in (0 never)
};
std::mutex g_seen_mu;
Seen g_zr_plate, g_zr_word;  // (Round 7) the HUD's ZR plate (CommandGuide_00 P_ZR_00) and its word (T_CommandZR_00), TV
Seen g_cross, g_rbox[2];  // the HUD's d-pad on the TV; R's box on the TV (0) and the GamePad (1)
std::atomic<uint64_t> g_pass{1};
std::atomic<uint32_t> g_cross_pane{0}, g_baton_pane{0};  // the TV HUD's d-pad and its Wind Waker (Pane::Draw)
std::atomic<int> g_hud_layout{0};                         // 0: A (items in), 1: B (d-pad lowered)

bool pane_seen(uint32_t pane, Seen& out) {
    constexpr uint32_t kParent = 0x0C, kSize = 0x3C, kFlags = 0x44, kAlpha = 0x45, kGlobal = 0x48;
    if (!(ld8(pane + kFlags) & 1)) return false;
    float fade = 1.f;
    uint32_t p = ld32(pane + kParent);
    for (int depth = 0; p; depth++, p = ld32(p + kParent)) {
        if (depth == 32 || !guest(p, 0x90) || !(ld8(p + kFlags) & 1)) return false;
        if (ld8(p + kFlags) & 2) fade *= ld8(p + kAlpha) / 255.f;  // (it hands its alpha down)
    }
    const float w = (float)ldf32(pane + kSize), h = (float)ldf32(pane + kSize + 4);
    // The pane's origin is its centre. (Measured on ZeldaSW2 17 Dec, diagnostics build a32e3a9: the byte read as the
    // base position, +0x47, was 0 on every pane, but taking it as top-left put the d-pad's items half a d-pad down and
    // right; as the centre, CrossKeyBtn_00 lands at (77, 167), where the screenshot shows the d-pad (116, 251 px at
    // 1.5 px a unit), and W_RDropSlide_00 at (1123, 171), the R box's centre in the layout file.)
    if (!(w > 0 && h > 0 && w < 2000 && h < 2000)) return false;
    const float x0 = -w * .5f, y0 = h * .5f;
    float left = 1e9f, right = -1e9f, bottom = 1e9f, top = -1e9f;
    for (int i = 0; i < 4; i++) {
        const float x = x0 + (i & 1 ? w : 0), y = y0 - (i & 2 ? h : 0);
        const float gx = (float)ldf32(pane + kGlobal) * x + (float)ldf32(pane + kGlobal + 4) * y + (float)ldf32(pane + kGlobal + 0xC);
        const float gy = (float)ldf32(pane + kGlobal + 0x10) * x + (float)ldf32(pane + kGlobal + 0x14) * y + (float)ldf32(pane + kGlobal + 0x1C);
        if (!std::isfinite(gx) || !std::isfinite(gy)) return false;
        left = std::min(left, gx), right = std::max(right, gx), bottom = std::min(bottom, gy), top = std::max(top, gy);
    }
    out.x = 640 + (left + right) / 2, out.y = 360 - (top + bottom) / 2, out.w = right - left, out.h = top - bottom;
    out.fade = fade, out.own = ld8(pane + kAlpha) / 255.f;
    return out.w > 1 && out.h > 1;
}
bool fresh(const Seen& s) { return s.pass && s.pass + 3 >= g_pass.load(std::memory_order_relaxed); }
// The R box the game draws now, for the boxes' places (both copies are in the menu's 1280 x 720 layout units): the copy
// of the screen the menu is shown on (story_notebook::menu_screen), else the other one. (ZeldaSW2 17 Dec, handheld,
// single screen: the game draws its menu through the TV-tagged copy, "R box fresh 1 (TV 1, GamePad 0)".)
// The boxes always go on HUD screen 0, drawn over the game's picture in the window: the Switch renderer (deko) never
// draws screen 1's lists (only gfx/vulkan/present.cpp calls guesthud::gamepad_frame; overlay.cpp calls
// guesthud::frame, which draws screen 0), so boxes published on screen 1 were never seen.
void shown_rbox(Seen& out) {
    const uint32_t s = story_notebook::menu_screen(input::pro_controller());
    std::lock_guard lk(g_seen_mu);
    out = g_rbox[s == 0 ? 0 : 1];
    if (!fresh(out)) out = g_rbox[s == 0 ? 1 : 0];
}

// ---- drawing (the frame boundary) ----
// In play: the d-pad's three items beside the game's own d-pad picture, each beside its own button (left of left,
// right of right, below down) as the Wind Waker sits above up, without touching it: in the cross's 58 units the
// buttons' outer edges are 27.6 from the centre (dpad_art.h: centres 17.4, radius 10.2), so an icon 56 wide (the
// Wind Waker's stick looks about that big; its picture, P_Baton_00, is 70.8 with room round the stick) sits 57 out.
// On the Items screen: three boxes like the game's Y / X / R ones (the same picture, 260 x 106), at 0.70 of their size,
// right-aligned with R's box in the band above the row, right of the MAP tab, 8 units above the row (clear of the
// paper's torn top edge). Inside, as the Y box shows its disc and item (measured on the console's picture: the disc
// ends 99 units from the box's left, the item starts 34 further): the d-pad label 84 wide, 62 left of the centre
// (its buttons reach 40 from its centre), the item 70 wide (the game's icon size) 45 right of the centre.
// (Round 4, the owner: the Wind Waker overlaps the up button a little; the other three should match.) Measured on
// ZeldaSW2 (e_play2.png, 1080p): the Wind Waker's stick centre 50 px above the cross centre (43 units; 1 unit = 1.16 px
// there), its lower end over the up button; our items were 57 units out, clear of their buttons. Two layouts:
// A: the items 43 out, over their buttons as the Wind Waker is (kIconDistIn); B: the d-pad and its items 14 lower,
// the Wind Waker held where it was, the items 57 out (kLower): even gaps all round.
constexpr float kCrossUnits = 58, kIconUnits = 56, kIconDist = 57, kIconDistIn = 43, kLower = 14;
constexpr float kBoxScale = 0.70f, kBoxW = 260, kBoxH = 106, kBoxPitch = 285, kBoxCap = 38, kBoxAlpha = 200,
                kLabelX = -62, kLabelW = 84, kItemX = 45, kItemW = 70, kBoxGap = 3;
// Round 7 (the owner): the Y / X / R strip and its boxes moved down, a small margin above the grid's shadow boxes, so the
// d-pad's boxes sit inside the inner parchment, just under the light blue band at the paper's top. Measured on
// ZeldaSW2 17 Dec (j2.png, 1080 lines, 1.5 px a unit): the band y 54-78, the d-pad boxes from y 57, the strip's boxes
// y 182-328, the grid's shadow boxes from y 367. The strip 17 units (25.5 px) lower leaves 13 px above the grid; the
// gap above it 3 units instead of 8 (7.5 px less): the d-pad boxes from about y 90.
std::atomic<float> g_strip_down{17};
// the strip's layout root (N_DropSlide_00's parent; TV, GamePad). Round 8 (the owner: "the Y / X / R button pictures, their
// yellow glow and the item icons are no longer in their boxes' right positions"): N_DropSlide_00 holds only the boxes,
// their Float windows and hit panes; the buttons P_Y_00 / P_X_00 / P_R_00 (their glow and item icon their children)
// and the Switch windows are its siblings (IconSlideArea_00.bflyt), so they stayed 17 units up. The root moves all.
std::atomic<uint32_t> g_strip_pane[2] = {};
Seen g_rfloat;            // (Round 8) R's Float window (W_RDropSlideFloat_00): shown and pulsing while an item is held
Seen g_yfloat, g_xfloat;  // (Round 9) Y's and X's (W_YDropSlideFloat_00, W_XDropSlideFloat_00)
// (Round 9) the bow's arrow box in the play HUD: Main_00's part L_Arrow_00 (168 x 67; CrawlingDirection_00's parts of
// that name are 80 x 54) as drawn, for the L line to sit beside its arrow. Round 10 (the owner: the L plate and "Switch
// Arrow" "shouldn't move while the arrows roll through"): the part itself, not its arrow P_Arrow_00, which the game's
// ArrowChange slides 40 units left as it fades while P_Arrow_01 comes in from 50 right (Arrow_00_ArrowChange.bflan);
// the part does not move, and its arrow at rest is centred on it (Arrow_00.bflyt: P_Arrow_00 at (0, 0), 68 x 67)
std::atomic<uint32_t> g_arrow_part{0};
Seen g_arrow_box;
Seen g_item_mask;         // (Round 8) the shade over the Items page while an item's Info is open (MenuItem_00 P_ItemMask_00)
Seen g_bag_mask;          //           and while a bag is open (P_BagItemMask_00); logged, see menu_boxes
std::atomic<uint32_t> g_drag_cell{0};  // the grid cell being dragged (moveDragSelection's this)
constexpr int kBoxOrder[kDirs] = {0, 2, 1};  // left to right: d-pad left, down, right (as the buttons sit)

struct Out {
    std::vector<hud::Command> cmds;
    std::vector<hud::Handle> pics;
    std::vector<hud::Command> texts;  // in the game's menu font (game_look::Look), drawn last
    void add(hud::Command c, hud::Handle pic = 0) {
        c.anchor = hud::Anchor::Center;  // layout-based places: the picture's centre stays the layout's
        cmds.push_back(std::move(c));
        pics.push_back(pic);
    }
    void picture(hud::Handle pic, float x, float y, float w, float h, uint32_t rgba, float u0 = 0, float u1 = 1,
                 hud::Blend blend = hud::Blend::Alpha) {
        if (!pic) return;
        hud::Command c;
        c.kind = hud::Command::Picture;
        c.x = x, c.y = y, c.w = w, c.h = h, c.rgba = rgba, c.u0 = u0, c.u1 = u1, c.blend = blend;
        add(c, pic);
    }
    // a window of the game's (its left end, the end's last column stretched, the end mirrored), from a picture made of
    // the end and its mirror side by side (Art::Window); cap: the ends' drawn width
    template <class W>
    void window(const W& win, float x, float y, float w, float h, float cap, uint32_t rgba, hud::Blend blend = hud::Blend::Alpha) {
        const float last = (win.cap - 0.5f) / (2 * win.cap);  // the centre of the left end's last column (no filtering in)
        picture(win.pic, x, y, cap, h, rgba, 0, 0.5f, blend);
        picture(win.pic, x + cap, y, w - 2 * cap, h, rgba, last, last, blend);
        picture(win.pic, x + w - cap, y, cap, h, rgba, 0.5f, 1, blend);
    }
    void rect(float x, float y, float w, float h, uint32_t rgba) {
        hud::Command c;
        c.kind = hud::Command::Rect;
        c.x = x, c.y = y, c.w = w, c.h = h, c.rgba = rgba;
        add(c);
    }
};
uint32_t with_alpha(uint32_t rgb, float a) { return (rgb & 0xFFFFFF00u) | uint32_t(std::clamp(a, 0.f, 1.f) * 255.f + 0.5f); }

// the pictures of our own: the game's box (DropSlideL_00, read from the player's pack) and the d-pad labels
struct Art {
    uint64_t generation = ~0ull;
    // A window's picture: its left end, and its right end (the left mirrored) beside it, in one picture (Round 8: the
    // HUD store keeps at most 32 pictures for a mod, guest_hud.h kMaxImages, with the item icons and text; the Float
    // window's own two were refused and it never showed, ZeldaSW2 17 Dec r8c_session.log)
    struct Window { hud::Handle pic = 0; float cap = 38; };  // cap: the end's width (its picture's, in layout units)
    Window box, glow, float_w;  // the box (DropSlideL_00), its Switch glow (DropSlideSwichL_00), its Float (DropSlideFloatL_00)
    hud::Handle label[kDirs] = {}, l_plate = 0;
    uint64_t box_tried = 0;  // the pass of the last try to read the box (retried every 300 passes until read)
} g_art;
game_look::Look g_look(kOwner, "dpad-items");  // the counts in the game's menu font
void art_handles() {
    auto& store = hud::store();
    const uint64_t gen = store.state_generation();
    if (g_art.generation != gen) g_art = Art{}, g_art.generation = gen;
    if (!g_art.box.pic && (!g_art.box_tried || g_frames >= g_art.box_tried + 300)) {
        g_art.box_tried = g_frames ? g_frames : 1;
        game_layouts::Image img;
        std::string error;
        // The window's left end and, for its right end, the same picture mirrored: the HUD store takes u0 <= u1 only (a
        // mirrored draw, u 1 -> 0, made it drop the whole list: no box was ever shown, ZeldaSW2 17 Dec)
        auto made = [](hud::Handle h, const char* what) {
            if (!h) LOG("[dpad-items] the HUD store refused the picture of %s (its limit of pictures or pixels)", what);
            return h;
        };
        auto window = [&](Art::Window& out, const char* what) {
            const uint32_t w = img.width, h = img.height, w2 = 2 * w;
            std::vector<uint8_t> m(size_t(w2) * h * 4);
            for (uint32_t y = 0; y < h; y++)
                for (uint32_t x = 0; x < w; x++) {
                    std::memcpy(&m[(y * w2 + x) * 4], &img.rgba[(y * w + x) * 4], 4);
                    std::memcpy(&m[(y * w2 + w2 - 1 - x) * 4], &img.rgba[(y * w + x) * 4], 4);
                }
            out.pic = made(store.create_image(kOwner, w2, h, w2 * 4, m.data(), m.size()), what);
            out.cap = float(w);
        };
        // with the frame's own material (its black and white colours), as the game draws the Y / X / R boxes: without
        // it ours were much darker (ZeldaSW2 17 Dec, e_items4.png: inside 75,75,71 against the Y box's 129,131,122)
        auto with_material = [](const char* spec) {
            std::string m;
            const std::string s = spec;
            const bool found = game_layouts::material_for(s, m);
            if (log_on()) LOG("[dpad-items] %s: material %s", spec, found ? m.c_str() : "(none found)");
            return found ? s + "#" + m : s;
        };
        if (game_layouts::texture(with_material("IconSlideArea_00/DropSlideL_00^t"), img, error)) window(g_art.box, "the box");
        else if (log_on()) LOG("[dpad-items] the game's box picture is not readable (%s): plain boxes", error.c_str());
        // the box's glow when an item is put on it (the game's Switch window, W_*DropSlideSwich_00)
        if (game_layouts::texture(with_material("IconSlideArea_00/DropSlideSwichL_00^t"), img, error)) window(g_art.glow, "the Switch glow");
        // the box's anticipation while an item is held (the game's Float window, W_*DropSlideFloat_00)
        if (game_layouts::texture(with_material("IconSlideArea_00/DropSlideFloatL_00^t"), img, error)) {
            // (its colour is the material's, set by the game as it draws: dpad_items_recolour logs "drawn yellow"; a
            // picture with no colour of its own adds nothing, so its shape (alpha) is taken in white)
            uint32_t top = 0;
            for (size_t i = 0; i + 3 < img.rgba.size(); i += 4) top = std::max<uint32_t>({top, img.rgba[i], img.rgba[i + 1], img.rgba[i + 2]});
            if (top < 64)
                for (size_t i = 0; i + 3 < img.rgba.size(); i += 4) img.rgba[i] = img.rgba[i + 1] = img.rgba[i + 2] = 255;
            window(g_art.float_w, "the Float window");
            if (log_on()) {
                uint32_t mx[4] = {}, sum[4] = {};
                for (size_t i = 0; i + 3 < img.rgba.size(); i += 4)
                    for (int k = 0; k < 4; k++) mx[k] = std::max<uint32_t>(mx[k], img.rgba[i + k]), sum[k] += img.rgba[i + k];
                const uint32_t n = std::max<uint32_t>(1, uint32_t(img.rgba.size() / 4));
                LOG("[dpad-items] the Float window's end: %u x %u, max %u %u %u %u, mean %u %u %u %u", img.width, img.height,
                    mx[0], mx[1], mx[2], mx[3], sum[0] / n, sum[1] / n, sum[2] / n, sum[3] / n);
            }
        }
        // the bow's L plate: the HUD's R plate (CommandGuide_00 P_R_00, R^f) mirrored, as the Switch's L is R's mirror
        if (game_layouts::texture(with_material("CommandGuide_00/R^f"), img, error)) {
            std::vector<uint8_t> m(img.rgba.size());
            for (uint32_t y = 0; y < img.height; y++)
                for (uint32_t x = 0; x < img.width; x++)
                    std::memcpy(&m[(y * img.width + x) * 4], &img.rgba[(y * img.width + (img.width - 1 - x)) * 4], 4);
            g_art.l_plate = made(store.create_image(kOwner, img.width, img.height, img.width * 4, m.data(), m.size()), "the L plate");
        }
        else if (log_on()) LOG("[dpad-items] the HUD's R plate is not readable (%s): the bow's L line has no plate", error.c_str());
    }
    static const int kArtDir[kDirs] = {dpad_art::kLeft, dpad_art::kRight, dpad_art::kDown};
    auto made_label = [](hud::Handle h) {
        if (!h) LOG("[dpad-items] the HUD store refused a label's picture (its limit of pictures or pixels)");
        return h;
    };
    for (int d = 0; d < kDirs; d++)
        if (!g_art.label[d]) {
            constexpr int kSize = 96;
            const auto px = dpad_art::draw(kSize, dpad_art::Look::kLabel, kArtDir[d]);
            g_art.label[d] = made_label(store.create_image(kOwner, kSize, kSize, kSize * 4, px.data(), px.size()));
        }
}

void hud_items(Cpu* c, Out& o, const Seen& cross, const uint8_t items[kDirs], const bool usable[kDirs]) {
    const float k = cross.w / kCrossUnits, icon = kIconUnits * k;
    const float dist = (g_hud_layout.load(std::memory_order_relaxed) == 0 ? kIconDistIn : kIconDist) * k;
    const float dx[kDirs] = {-dist, dist, 0}, dy[kDirs] = {0, 0, dist};
    for (int d = 0; d < kDirs; d++) {
        if (items[d] == kNone) continue;
        const hud::Handle pic = item_ring_icons::handle(c, items[d], kOwner);
        o.picture(pic, cross.x + dx[d] - icon / 2, cross.y + dy[d] - icon / 2, icon, icon,
                  with_alpha(0xFFFFFF00u, (usable[d] ? 1.f : 0.4f) * cross.fade));
    }
}

// a d-pad box's place (TV units of the menu's 1280 x 720 layout): its centre, size and scale
struct BoxPlace { float cx = 0, cy = 0, w = 0, h = 0, s = 0, k = 0; };
// a point (layout units: centre origin, y up) on a d-pad box for touch. Round 8 (the owner: "the d-pad boxes only respond
// when my finger is noticeably higher than the box; Y / X / R respond where they're drawn"): the game's touch areas
// for its boxes are the panes B_Y_00 / B_X_00 / B_R_00 (IconSlideArea_00.bflyt): 260 x 128 at 14 units up, round
// a box of 260 x 106 at 1 down, so they reach 15 units higher and are 22 taller than the box drawn. Ours are the same
// at the box's scale (they were exactly the box).
bool on_box(const BoxPlace& b, float lx, float ly) {
    constexpr float kHitH = 128, kHitUp = 15;
    return std::fabs(lx - (b.cx - 640)) <= b.w / 2 && std::fabs(ly - (360 - b.cy + kHitUp * b.s)) <= kHitH * b.s / 2;
}
BoxPlace box_place(const Seen& rbox, int dir) {
    BoxPlace b;
    b.k = rbox.h / kBoxH, b.s = kBoxScale * b.k;  // TV units per box unit: the live strip, then ours
    b.w = kBoxW * b.s, b.h = kBoxH * b.s;
    int i = 0;
    while (i < kDirs - 1 && kBoxOrder[i] != dir) i++;
    const float right = rbox.x + rbox.w / 2;
    b.cx = right - b.w / 2 - (kDirs - 1 - i) * kBoxPitch * b.s;
    b.cy = rbox.y - rbox.h / 2 - kBoxGap * b.k - b.h / 2;
    return b;
}

// The number the game shows on an item's box (its display table at 100E7AB8 / 100E7E48, read 17 Dec; the save
// info's bytes, as cheats.cpp writes them): arrows (s+0x89, max s+0x8F) on the bows, bombs (s+0x8A, max s+0x90),
// All-Purpose Bait by its place (s+0xA0+key, max 3), spoils and the Joy Pendant (s+0xBC.., max 99, only when not
// 0). In orange (255, 80, 0) when full, as the game's "Num" animation's second frame. The Picto Box's photo count
// is not shown (where the game keeps it is not settled).
struct Count { int n = -1; bool full = false; };
Count count_of(uint32_t info, uint8_t item, uint8_t key) {
    Count c;
    if (!info) return c;
    auto both = [&](uint32_t at, int max) { c.n = ld8(info + at), c.full = c.n >= max; };
    if (item == 0x27 || item == 0x35 || item == 0x36) both(0x89, ld8(info + 0x8F));
    else if (item == 0x31) both(0x8A, ld8(info + 0x90));
    else if (item == 0x82 && key >= 0x24 && key <= 0x2B) both(0xA0 + key, 3);
    else if (item >= 0x45 && item <= 0x4B) { both(0xBC + (item - 0x45), 99); if (c.n == 0) c.n = -1; }
    else if (item == 0x1F) { both(0xC3, 99); if (c.n == 0) c.n = -1; }
    return c;
}

// an item put on a box: it flies there as the game's own flight does (start_flight: 02632BBC, distance / 8 a step, 8
// logic steps, its sound and the cell's Decide), the box shows it when it lands, then a light settle and the box's
// Switch glow. Round 4 (the owner): the game's floating icon (sMenuIcon, *0x101F5578) is drawn at 1.3 times a grid icon
// with a cyan-white glow (BtnItemIcon_00_Float: N_ItemIcon_00 1.3, P_BtnFloat_00 alpha 128-220) and under our HUD
// boxes, so ours went white, stayed large and blinked on arrival. Ours now: the game's icon not drawn
// (dpad_items_hide_pane) and the item drawn here over the boxes, shrinking on the way from its grid size (about 2.2
// times the box's icon: measured on ZeldaSW2 17 Dec, e_items4.png, the grappling hook 120 px in the grid, 55 px in its
// box) to exactly its size in the box, the last step on the box's own place.
// Round 6 (the owner): the target box glows while the item travels (as the game's own X / Y / R boxes do) and goes dark
// when it arrives; the item travels and settles smoothly: no white blink and no larger icon at the end (the game's
// floating icon, drawn 1.3 times a grid icon with its cyan-white glow, showed for a step at the end when our hide
// ran out before the game hid it, and the 4% settle is gone). A touch drop flies 3 steps (the game's own drop flight:
// half the way a step, about 2 to 3 steps).
constexpr uint64_t kFlightSteps = 8, kDropSteps = 3, kHideMargin = 4;
constexpr float kGridToBox = 2.2f;
uint64_t g_land[kDirs] = {};  // the step the item lands on its box (0: none flying)
struct Flight { float x = 0, y = 0; uint64_t start = 0, steps = kFlightSteps; uint8_t item = 0; };
Flight g_fly[kDirs];          // where it starts (TV units), when, how long, which item
std::atomic<uint64_t> g_hide_float_until{0};  // the game's floating icon not drawn before this step
// The game's own X / Y / R flights (beginKeySelection 02632BBC from selectCollectItem 0269451C), drawn the same way:
// our icon from the grid's size to the box's, the game's floating icon hidden (Round 6: "the same smoother finish for
// the stock X / Y / R assign too"). Layout units (centre origin, y up); the game thread writes, the frame boundary reads.
struct StockFlight { float x0 = 0, y0 = 0, x1 = 0, y1 = 0; uint64_t start = 0; uint8_t item = kNone; };
StockFlight g_stock_fly;
std::atomic<bool> g_stock_smooth{true};  // (debug server: dpadsmooth 0 shows the game's own for comparison)
// a touch drag over the screen (moveDragSelection 026315AC): the finger's place (layout units: centre origin, y up)
// and its step. Round 7 (the owner): the box under the finger counts, not one the dragged icon overlaps.
float g_drag_x = 0, g_drag_y = 0;
uint64_t g_drag_step = 0;
// an item that can go on the d-pad: a grid cell with a key the d-pad takes (not the bags themselves)
// (its +0xFC flag is left out: the game clears it as the lift ends and the drag goes on, finishFloatSelection 0263198C,
// and the first drag's Float went out after 28 steps with the game's still pulsing: ZeldaSW2 17 Dec r8j_session.log
// 1551-1720; the drag shows while R's Float window does)
bool dpad_cell(uint32_t cell) {
    if (!guest(cell, 0x100)) return false;
    const uint8_t key = uint8_t(ld32(cell + 0xF4));
    return key != kNone && key != 0x04 && key != 0x0B && key != 0x12 && key_offset(key) >= 0;
}
// the glows' colours: the grid's highlights (X / Y / R the game's yellow FFE100, the d-pad the ITEMS tab's blue as
// on the screen, 0 198 250: e_items4.png), added to the box as the game's Switch window adds its cyan (measured on
// ZeldaSW2 17 Dec, anim/stock_02.png, the Y box mid-flight: (121,123,113) became (116,230,245), about half the cyan
// (0,215,255) added: its material adds light, the box and its contents show through)
constexpr uint32_t kGlowBlue = 0x00C6FA00u, kGlowYellow = 0xFFE10000u, kGlowYellowLow = 0xFFAA0000u;
constexpr float kGlowCap = 38;  // the Switch window's frame: 38 units at each end, the window 292 x 137

void menu_boxes(Cpu* c, Out& o, const Seen& rbox, const uint8_t items[kDirs], uint32_t info) {
    art_handles();
    const uint64_t now = step();
    const size_t first_cmd = o.cmds.size(), first_text = o.texts.size();
    Seen rfloat, yfloat, xfloat, item_mask, bag_mask;
    {
        std::lock_guard lk(g_seen_mu);
        rfloat = g_rfloat, yfloat = g_yfloat, xfloat = g_xfloat, item_mask = g_item_mask, bag_mask = g_bag_mask;
    }
    if (log_on() && g_drag_step + 1 >= now) {  // (diagnostics, round 9: the game's three Float windows during a drag)
        static std::string last;
        char line[160];
        auto a = [](const Seen& v) { return fresh(v) ? int(v.own * v.fade * 255 + 0.5f) / 10 * 10 : -1; };
        snprintf(line, sizeof line, "Y %d X %d R %d; finger (%.0f, %.0f)", a(yfloat), a(xfloat), a(rfloat), g_drag_x, g_drag_y);
        if (last != line) last = line, LOG("[dpad-items] diag floats: %s", line);
    }
    // Round 8 (the owner: "while I'm holding an item, Y / X / R show an animated glow anticipating the drop, then go solid
    // when I'm over them. The d-pad boxes should do exactly the same, in blue"): the game's Float window on its boxes
    // (IconSlideArea_00_Float.bflan: alpha 150 -> 220 -> 150 every 30 frames, 60-frame loop; FloatCancel fades it out
    // over 5) is followed: ours shows while R's does, at R's own alpha, for an item the d-pad takes
    // Round 9 (the owner: "dragging over R dims the d-pad boxes' glow, but dragging over a d-pad box leaves Y / X / R glowing";
    // make both as the game): the game keeps the other boxes' Float pulsing while the finger is over one (ZeldaSW2 17 Dec,
    // r9a_session.log "diag floats": over Y, Y's Float gone, X and R still 150..220). Ours followed R's alone, so it went
    // out over R: now it follows whichever of the three still shows (they pulse in step), so only the box under the
    // finger changes, as the game's own boxes do
    {
        const Seen* best = &rfloat;
        for (const Seen* f : {&yfloat, &xfloat})
            if (fresh(*f) && (!fresh(*best) || f->own * f->fade > best->own * best->fade)) best = f;
        rfloat = *best;
    }
    const uint32_t drag_cell = g_drag_cell.load(std::memory_order_relaxed);
    const bool anticipate = fresh(rfloat) && rfloat.own > 0 && dpad_cell(drag_cell);
    if (log_on() && g_drag_step + 1 >= now) {  // (diagnostics, round 8)
        static std::string last;
        char line[200];
        snprintf(line, sizeof line, "R Float fresh %d own %.2f; cell %08X (+0xFC %d, key %02X): anticipate %d", fresh(rfloat),
                 rfloat.own, drag_cell, guest(drag_cell, 0x100) ? ld8(drag_cell + 0xFC) : -1,
                 guest(drag_cell, 0x100) ? ld32(drag_cell + 0xF4) & 0xFF : 0xFFu, anticipate);
        if (last != line) last = line, LOG("[dpad-items] diag drag: %s", line);
    }
    // The Float and Switch pictures are kept in use (an invisible draw: black added, which adds nothing; alpha 0 would be
    // skipped by ImGui and the texture never drawn) while the boxes show:
    // the overlay makes a picture's texture at its first use and retires it when unused (overlay/guest_hud.cpp frame()),
    // and a drag's first Float never showed (ZeldaSW2 17 Dec: r8d g1.png, r8f b3.png; the next drags' did, b4.png)
    for (const hud::Handle keep : {g_art.float_w.pic, g_art.glow.pic})
        if (keep) o.picture(keep, rbox.x, rbox.y, 1, 1, 0x000000FFu, 0, 1, hud::Blend::Additive);
    struct Flying { float x, y, w; uint8_t item; };
    std::vector<Flying> flights;  // drawn last, over every box
    for (int i = 0; i < kDirs; i++) {
        const int d = kBoxOrder[i];
        const BoxPlace b = box_place(rbox, d);
        const float s = b.s, w = b.w, h = b.h, cap = kBoxCap * s, cx = b.cx, cy = b.cy, x = cx - w / 2, y = cy - h / 2;
        const uint32_t box = with_alpha(0xFFFFFF00u, kBoxAlpha / 255.f * rbox.fade);
        if (g_art.box.pic) {
            o.window(g_art.box, x, y, w, h, cap, box);
        } else {
            o.rect(x, y, w, h, with_alpha(0x80827C00u, kBoxAlpha / 255.f * rbox.fade));
        }
        const bool flying = g_land[d] && now < g_land[d];
        // while its item flies in, or a dragged item is over it (the game's boxes: startFloat 0266FF54 at the
        // assignment, cancelFloat once the flight is over; the hovered box during a drag)
        // (the drag's point is reported as the finger moves; a finger held still keeps the last one while the game's
        // boxes still float: ZeldaSW2 17 Dec, g45.png, a still finger on the left box showed the Float, not the Switch)
        const bool held = g_drag_step + 1 >= now || (fresh(rfloat) && rfloat.own > 0);
        const bool hovered = held && on_box(b, g_drag_x, g_drag_y);
        const bool glowing = (flying || hovered) && g_art.glow.pic;
        if (log_on()) {  // (diagnostics, round 8: the first drag's Float shown late)
            static int last[kDirs] = {-1, -1, -1};
            const int st = flying | hovered << 1 | glowing << 2 | anticipate << 3 | (g_art.float_w.pic != 0) << 4;
            if (last[d] != st)
                last[d] = st, LOG("[dpad-items] diag box %d: flying %d (land %llu, now %llu), hovered %d (%.0f, %.0f), glowing %d, "
                                  "anticipate %d, float pic %d", d, flying, (unsigned long long)g_land[d], (unsigned long long)now,
                                  hovered, g_drag_x, g_drag_y, glowing, anticipate, g_art.float_w.pic != 0);
        }
        if (anticipate && !glowing && g_art.float_w.pic) {
            // the Float window over the box: 276 x 122 round 260 x 106, scale (1, 0.94), added in blue as the Switch's
            const float fw = 276 * s, fh = 122 * 0.94f * s;
            const size_t before = o.cmds.size();
            o.window(g_art.float_w, cx - fw / 2, cy - fh / 2, fw, fh, g_art.float_w.cap * s,
                     with_alpha(kGlowBlue, 0.55f * rfloat.own * rbox.fade), hud::Blend::Additive);
            static uint64_t logged = 0;
            if (log_on() && i == 0 && now > logged + 60 && o.cmds.size() == before + 3) {
                logged = now;
                const hud::Command& m = o.cmds[before + 1];
                LOG("[dpad-items] diag float: %.1f,%.1f %.1fx%.1f u %.3f-%.3f rgba %08X blend %d pic %u", m.x, m.y, m.w, m.h, m.u0,
                    m.u1, m.rgba, int(m.blend), unsigned(o.pics[before + 1]));
            }
        }
        // the Switch window over the box (its own size: 292 x 137 round 260 x 106, its ends 38 units), added in blue
        // as the game adds its cyan (kGlowBlue), under the label and the item. Round 7 (the owner): ours was a solid
        // block (drawn over the box, not added); the X / Y / R boxes glow yellow (dpad_items_recolour).
        if (glowing) {
            const float gw = 292 * s, gh = 137 * s, gcap = kGlowCap * s, gx = cx - gw / 2, gy = cy - gh / 2;
            // (the stock window adds about half its colour: 0.55 of the blue adds (0, 109, 137), the stock's (0, 107, 132))
            o.window(g_art.glow, gx, gy, gw, gh, gcap, with_alpha(kGlowBlue, 0.55f * rbox.fade), hud::Blend::Additive);
        }
        const float lw = kLabelW * s;
        o.picture(g_art.label[d], cx + kLabelX * s - lw / 2, cy - lw / 2, lw, lw, with_alpha(0xFFFFFF00u, rbox.fade));
        if (flying) {
            // its place and size at this step: 1/8 of the way at the start's step, the box's own on the last
            const Flight& f = g_fly[d];
            const float t = std::clamp(float(now - f.start + 1) / float(f.steps), 0.f, 1.f);
            const float ex = cx + kItemX * s, ew = kItemW * s, sw = ew * kGridToBox;
            const float fx = f.x + (ex - f.x) * t, fy = f.y + (cy - f.y) * t, fw = sw + (ew - sw) * t;
            flights.push_back({fx, fy, fw, f.item ? f.item : items[d]});
            continue;
        }
        if (items[d] == kNone) continue;
        const float iw = kItemW * s, ix = cx + kItemX * s;
        o.picture(item_ring_icons::handle(c, items[d], kOwner), ix - iw / 2, cy - iw / 2, iw, iw,
                  with_alpha(0xFFFFFF00u, rbox.fade));
        // the count, at the icon's bottom right as the game's T_Num_00 (measured on the game's Y box: its centre
        // 0.34 / 0.42 of the icon right / down, 0.40 of it high)
        const Count n = count_of(info, items[d], g_keys.k[d]);
        if (n.n >= 0) {
            hud::Command t;
            t.kind = hud::Command::Text;
            t.text = story_notebook::font::kBold + std::to_string(n.n);
            t.size = 0.40f * kItemW * s;
            const float tw = g_look.measure(story_notebook::font::plain_text(t.text), t.size);
            t.x = ix + 0.34f * kItemW * s - tw / 2, t.y = cy + 0.42f * kItemW * s - t.size / 2;
            t.rgba = with_alpha(n.full ? 0xFF500000u : 0xFFFFFF00u, rbox.fade);
            t.anchor = hud::Anchor::Center;
            o.texts.push_back(t);
        }
    }
    // the game's own X / Y / R flight: from the grid's size to the box's (the game's box icon: 70 of its units)
    const StockFlight sf = g_stock_fly;
    if (sf.item != kNone && now >= sf.start && now < sf.start + kFlightSteps) {
        const float k = rbox.h / kBoxH, t = std::clamp(float(now - sf.start + 1) / kFlightSteps, 0.f, 1.f);
        const float ew = kItemW * k, sw = kItemW * kBoxScale * kGridToBox * k;
        flights.push_back({640 + sf.x0 + (sf.x1 - sf.x0) * t, 360 - (sf.y0 + (sf.y1 - sf.y0) * t), sw + (ew - sw) * t, sf.item});
    }
    for (const Flying& f : flights)
        o.picture(item_ring_icons::handle(c, f.item, kOwner), f.x - f.w / 2, f.y - f.w / 2, f.w, f.w,
                  with_alpha(0xFFFFFF00u, rbox.fade));
    // Round 8 (the owner: "while Info is open, the rest of the screen is shaded out, but the d-pad boxes aren't"): the game
    // shades the page with MenuItem_00's P_ItemMask_00 (1290 x 730, alpha animated) drawn over the strip; our boxes,
    // drawn after the game's picture, are darkened by its alpha as if under it (measured on ZeldaSW2 17 Dec: the owner's
    // 15463600.jpg, the Y box 133 -> 56, 0.42 of its light)
    // The mask's alpha reaches 200 (r8a_session.log 1271-1284) while the page shows 0.42 of its light, so it darkens by
    // 0.74 of its alpha (0.58 / 0.78; with its full alpha our opaque parts went to 0.21: i0.png, the label 134 -> 28)
    constexpr float kMaskShade = 0.74f;
    float shade = fresh(item_mask) ? std::clamp(item_mask.fade * item_mask.own * kMaskShade, 0.f, 1.f) : 0.f;
    // In a bag the page's shade (P_BagItemMask_00, alpha 200: r8f_session.log 1513-1519) lies under the strip, which the
    // game dims a little itself: the Y box 0.73 of its light, ours 0.81 (their see-through over the darker paper only),
    // ZeldaSW2 17 Dec b1.png against q1.png. 0.10 more at the mask's full alpha: 0.13 of it (0.10 / 0.78)
    constexpr float kBagShade = 0.13f;
    if (fresh(bag_mask)) shade = std::max(shade, std::clamp(bag_mask.fade * bag_mask.own * kBagShade, 0.f, 1.f));
    if (shade > 0) {
        const float k = 1.f - shade;
        auto darken = [k](uint32_t rgba) {
            const uint32_t r = uint32_t(((rgba >> 24) & 0xFF) * k), g = uint32_t(((rgba >> 16) & 0xFF) * k),
                           b = uint32_t(((rgba >> 8) & 0xFF) * k);
            return r << 24 | g << 16 | b << 8 | (rgba & 0xFF);
        };
        for (size_t i = first_cmd; i < o.cmds.size(); i++) o.cmds[i].rgba = darken(o.cmds[i].rgba);
        for (size_t i = first_text; i < o.texts.size(); i++) o.texts[i].rgba = darken(o.texts[i].rgba);
    }
}

void publish(Out& o, uint32_t screen) {
    auto& store = hud::store();
    if (g_drawn && screen != g_screen) store.drop(kOwner);
    g_screen = screen;
    if (screen == 1) story_notebook::fit_to_screen(o.cmds, 1);  // (laid out in the 1280 x 720 layout units)
    std::vector<hud::Handle> text_images;
    std::vector<hud::Command> texts;
    if (!o.texts.empty()) {
        texts = g_look.render(std::move(o.texts), text_images, screen);
        story_notebook::fit_to_screen(texts, screen);
    }
    const hud::Handle list = store.begin(kOwner, screen);
    if (!list) return;
    for (size_t i = 0; i < o.cmds.size(); i++) {
        if (o.pics[i]) store.picture(kOwner, list, o.pics[i], o.cmds[i]);
        else store.append(kOwner, list, o.cmds[i]);
    }
    if (!texts.empty()) g_look.append(list, texts, text_images);
    if (!store.commit(kOwner, list)) {
        static std::string last;
        const std::string e = store.error(kOwner);
        if (e != last) last = e, LOG("[dpad-items] the HUD store dropped our list (%zu pictures): %s", o.cmds.size(), e.c_str());
    }
    g_drawn = true;
}
// ---- (Round 7) the bow's L: "Switch Arrow" under the ZR plate ----
// The owner: "with the bow drawn there's no prompt for L (switch arrows) or ZR (fire), so a new player wouldn't know".
// ZR's plate shows the game's own word for the shot (aim_controls.cpp: the R status Fire / Throw); for L the HUD has
// no plate (CommandGuide_00.bflyt has Y, X, R, ZR, A and B only), so its line is ours: the game's L icon (the icon
// font's U+E083, as the game's own texts print it) and the game's own word for the arrow switch (CommandGuide_00.msbt
// T_ACT_Command_24, the label of action 0x22, read from the player's game in its language), in the game's font with
// its border, white as the HUD's words, right-aligned with the ZR word one row below it.
std::atomic<int> g_l_word_state{0};  // 0 not read, 1 reading, 2 read, 3 failed
std::string g_l_word;                // (written before the state turns 2)
std::string g_fire_word;             // (round 10) ZR's "Fire" (T_ACT_Command_43, action 0x3D), with it
const std::string& l_word() {
    int expected = 0;
    if (g_l_word_state.compare_exchange_strong(expected, 1))
        std::thread([] {
            // (round 10) asked from the HUD's first passes now (measure_zr_word), while the game may still be opening
            // its 2D pack ("not open yet", then "can't read the game's 2D pack" once on ZeldaSW2 17 Dec r10es2.log):
            // tried again every second for up to 5 minutes, as the message font (port_wording.cpp message_font)
            std::string error;
            for (int tries = 0; tries < 300; tries++) {
                if (tries) std::this_thread::sleep_for(std::chrono::seconds(1));
                game_layouts::Bytes msbt;
                error.clear();
                if (!game_layouts::file("CommandGuide_00_msbt", "CommandGuide_00.msbt", msbt, error)) continue;
                const auto texts = msbt::texts(msbt);
                if (const auto it = texts.find("T_ACT_Command_24"); it != texts.end() && !it->second.empty()) {
                    if (const auto f = texts.find("T_ACT_Command_43"); f != texts.end()) g_fire_word = f->second;
                    g_l_word = it->second;
                    LOG("[dpad-items] the bow's L line: \"%s\" (CommandGuide_00.msbt T_ACT_Command_24), after %d tries", g_l_word.c_str(),
                        tries + 1);
                    g_l_word_state.store(2);
                    return;
                }
                error = "no T_ACT_Command_24";
                break;
            }
            LOG("[dpad-items] the bow's L line: the word could not be read (%s)", error.c_str());
            g_l_word_state.store(3);
        }).detach();
    static const std::string none;
    return g_l_word_state.load() == 2 ? g_l_word : none;
}
std::atomic<float> g_l_dx{0}, g_l_dy{0};  // (debug server "aiml DX DY") the L line's place, tuned on the console
// Round 10: the HUD writes ZR's word right-aligned at x 1230 (TV units; ZeldaSW2 17 Dec, the right edge of "Fire",
// "Tirer" and "Disparar" in bow3.png, fr_boat.png, es_boat.png), so a long word reaches left over the arrow box beside
// the plate ("Disparar" from 1137, the box's right edge at 1173.5). The word is measured once in the game's font at
// the HUD's size for plate words, 25.7 (calculated: our "Switch Arrow" at 21.5 drew 121 units, bow_compare.png; the
// game's own 145, bow_stock.png: 21.5 x 145 / 121 = 25.7), and the box goes that much further left, 4 units clear.
constexpr float kZrWordRight = 1230, kPlateWordSize = 25.7f, kArrowBoxRight = 1173.5f;
std::atomic<float> g_arrow_extra{-1};  // further left (units), -1 not measured yet
void measure_zr_word(Cpu* c) {
    if (g_arrow_extra.load(std::memory_order_relaxed) >= 0 || l_word().empty()) return;
    if (g_fire_word.empty()) {
        g_arrow_extra.store(0);
        return;
    }
    namespace font = story_notebook::font;
    const std::string text = font::kBold + font::kBlueEdge + g_fire_word;
    g_look.ui = &story_notebook::game_ui();
    g_look.load_glyphs(c, {text});
    const float w = g_look.measure(font::plain_text(text), kPlateWordSize);
    if (w <= 0) return;  // (glyphs not there yet: the next pass)
    const float extra = std::max(0.f, kArrowBoxRight - (kZrWordRight - w - 4));
    g_arrow_extra.store(extra);
    LOG("[dpad-items] ZR's word \"%s\": %.1f units wide; the arrow box %.1f units further left", g_fire_word.c_str(), w, extra);
}
void l_line(Cpu* c, Out& o) {
    Seen plate, word;
    {
        std::lock_guard lk(g_seen_mu);
        plate = g_zr_plate, word = g_zr_word;
    }
    const std::string& w = l_word();
    if (w.empty() || !fresh(plate) || plate.fade * plate.own <= 0) return;
    art_handles();
    namespace font = story_notebook::font;
    // sizes from the ZR plate (43 units high as drawn, ZeldaSW2 17 Dec r7c log): the L plate 0.7 of it (R^f is 68 x 38),
    // its letter 0.8 of the L plate, the word 0.5 of the ZR plate (the HUD's "Fire": about 20 units, m2.png). At the
    // first try (the plate as high, the word 0.62) the line was 232 units wide and reached X's item (m2.png)
    const float ph = plate.h * 0.7f, pw = ph * 68.f / 38.f, ls = ph * 0.8f, ws = plate.h * 0.5f;
    const std::string letter = "L", text = font::kBold + font::kBlueEdge + w;
    g_look.ui = &story_notebook::game_ui();
    g_look.load_glyphs(c, {letter, text});
    const float lw = g_look.measure(letter, ls), tw = g_look.measure(font::plain_text(text), ws);
    // Round 9: beside the arrow box (moved and made smaller while the bow is aimed, dpad_items_hud_shift): the L plate's
    // top level with the arrow icon's, its right edge 6 units left of the icon; the word under the plate as the game
    // writes a plate's word ("Fire" over the ZR plate's lower half), right-aligned with the plate so it stays clear of
    // the icon. Without the icon seen: where the icon is placed (the plate's centre 54 units left of ZR's)
    Seen icon;
    {
        std::lock_guard lk(g_seen_mu);
        icon = g_arrow_box;
    }
    const bool have_icon = fresh(icon) && icon.w > 0;
    if (have_icon) icon.w *= 68.f / 168.f;  // the arrow at rest in the part: 68 of its 168 units wide, as tall (TV units)
    const float icon_left = have_icon ? icon.x - icon.w / 2 : plate.x - plate.w / 2 - 6 - 51 - std::max(0.f, g_arrow_extra.load());
    const float icon_top = have_icon ? icon.y - icon.h / 2 : plate.y - 25;
    const float right = icon_left - 6 + g_l_dx.load(), top = icon_top + g_l_dy.load();
    const float left = right - pw, cy = top + ph / 2;
    const float fade = plate.fade * plate.own;
    // grey as the HUD's ZR plate (measured on ZeldaSW2 17 Dec, n2.png: about 134, 138, 144 over the temple's dark wall;
    // ours white was 238): the picture tinted 150, 154, 160 at 0.92
    if (g_art.l_plate) o.picture(g_art.l_plate, left, top, pw, ph, with_alpha(0x969AA000u, 0.92f * fade));
    hud::Command t;
    t.kind = hud::Command::Text;
    t.anchor = hud::Anchor::Center;
    t.text = letter, t.size = ls, t.x = left + pw / 2 + ph * 0.08f - lw / 2, t.y = cy - ls / 2;
    // the game's plate letters' grey (Round 8, the owner: ours was black; measured on ZeldaSW2 17 Dec, n8.png: the ZR plate's
    // letters about 84, ours 30), as the d-pad labels' arrows and the Y / X discs' letters
    t.rgba = with_alpha(0x54545400u, fade);
    o.texts.push_back(t);
    t.text = text, t.size = ws, t.x = right - tw, t.y = top + ph * 0.55f;
    t.rgba = with_alpha(0xFFFFFF00u, fade);
    o.texts.push_back(t);
    if (log_on()) {
        static float last = -1;
        if (last != plate.x + plate.y + (have_icon ? 10000 : 0)) {
            last = plate.x + plate.y + (have_icon ? 10000 : 0);
            LOG("[dpad-items] the bow's L line: ZR plate (%.0f, %.0f) %.0f x %.0f, word (%.0f, %.0f) %.0f x %.0f; arrow icon %s (%.0f, %.0f) "
                "%.0f x %.0f; L plate right %.0f top %.0f",
                plate.x, plate.y, plate.w, plate.h, word.x, word.y, word.w, word.h, have_icon ? "seen" : "not seen", icon.x, icon.y,
                icon.w, icon.h, right, top);
        }
    }
}

void draw(Cpu* c, const playctx::PlayContext& ctx, uint32_t info, bool items_page, bool menu_open) {
    uint8_t items[kDirs];
    bool any = false, usable[kDirs];
    for (int d = 0; d < kDirs; d++) {
        items[d] = item_now(info, g_keys.k[d]);
        any |= items[d] != kNone;
        usable[d] = ctxbtn::item_usable(ctx, items[d]) && !(g_blocked.load() & kDirBits[d]);
    }
    Seen cross, rbox;
    const uint32_t menu_screen = story_notebook::menu_screen(input::pro_controller());
    shown_rbox(rbox);
    {
        std::lock_guard lk(g_seen_mu);
        cross = g_cross;
    }
    cross.fade *= cross.own;  // (the HUD fades the cross itself too)
    const bool show_play = any && on_foot(ctx) && !playctx::first_person(ctx) && fresh(cross) && cross.fade > 0;
    // Round 11 (the owner: switching between MAP and Items, the d-pad boxes just vanish / appear while Y / X / R roll over and
    // fade): the page change is MenuItem_00's OutAll / InAll, 5 frames each: N_All_01 (over the Y / X / R strip) y 0 ->
    // -100 and alpha 255 -> 0, and back (MenuItem_00.bflan; N_All_01 and L_IconSlideArea_00 hand their alpha down, flags
    // 03). The boxes follow R's box's place and its parents' alpha already (pane_seen); they were drawn only while the
    // menu's tab is Items, which it is not during the roll (r8m / r9a logs: the tab goes 1 -> 0 with the menu's state
    // unchanged). Now also on the other tab while R's box is drawn part faded; a settled MAP page shows none.
    const bool rolling = !items_page && menu_open && fresh(rbox) && rbox.fade > 0.f && rbox.fade < 0.999f;
    const bool show_menu = (items_page && fresh(rbox)) || rolling;
    const bool show_l = !items_page && aim_l_prompt();
    if (log_on()) {  // (diagnostics) the decision, when it changes
        static std::string last;
        char line[300];
        snprintf(line, sizeof line, "items page %d, menu screen %u (pro %d, single %d), R box fresh %d (TV %d, GamePad %d), "
                 "cross fresh %d, show menu %d (rolling %d, R box at %.0f, %.0f, fade %.2f), play %d", items_page, menu_screen,
                 input::pro_controller(), screen_mode::single_screen(), fresh(rbox), fresh(g_rbox[0]), fresh(g_rbox[1]), fresh(cross),
                 show_menu, rolling, rbox.x, rbox.y, rbox.fade, show_play);
        if (last != line) last = line, LOG("[dpad-items] diag draw: %s", line);
    }
    // (only once our HUD draws: asked at the first passes, the game's font was not there yet and the page fell back to
    // the overlay font for good, ZeldaSW2 17 Dec r10es3.log "the game's menu font can't be read")
    if (show_play || show_l) measure_zr_word(c);
    if (!show_play && !show_menu && !show_l) {
        if (g_drawn) hud::store().drop(kOwner), g_drawn = false;
        return;
    }
    {
        uint8_t keep[kDirs + 1];
        for (int d = 0; d < kDirs; d++) keep[d] = items[d];
        keep[kDirs] = g_stock_fly.item;  // (a flying X / Y / R item's icon too)
        item_ring_icons::keep_only(keep, kDirs + 1, kOwner);
    }
    Out o;
    if (show_menu) {
        g_look.ui = &story_notebook::game_ui();
        std::vector<std::string> lines;
        for (int d = 0; d < kDirs; d++) {
            const Count n = count_of(info, items[d], g_keys.k[d]);
            if (n.n >= 0) lines.push_back(story_notebook::font::kBold + std::to_string(n.n));
        }
        if (!lines.empty()) g_look.load_glyphs(c, lines);
        menu_boxes(c, o, rbox, items, info);
    }
    else if (show_play) hud_items(c, o, cross, items, usable);
    if (show_l) l_line(c, o);
    publish(o, 0);
}

// ---- the menu's answer to our X press (game thread, inside the game's call) ----
// The game asks from per-frame code too (its callers 02714FDC, 0268F4F8, 02693EC0 are in hot_functions.txt), so
// while armed every call answers none (nothing is lifted onto X whichever caller acts on the press) and the first
// answer is the one kept: the key under the cursor either way.
void selected_value(Cpu* c, uint32_t menu, uint32_t focus) {
    std::lock_guard lk(g_mu);
    if (g_armed < 0) return;
    if (!g_answered) {
        Cpu call = *c;
        // 0268E99C(menu, focus): the place whose cell is `focus` (0268E910 compares each cell's answer with r4 at
        // 0268E968), getSelectedItemValue's own second argument (0268F434), else 0x2E
        const uint32_t idx = guest(menu, kChildren + 8) ? guest_call(&call, GC(0x0268E99C), {menu, focus}) : 0x2E;
        g_pending = {g_armed, uint8_t(c->r[3] & 0xFF), menu, idx};
        g_answered = true;
    }
    c->r[3] = kNone;  // the game lifts nothing: X keeps its item
}

// The game's own flight of the item from its place to a box (game thread): what it does for X / Y / R (0269451C:
// the cursor's place 0268E99C, checked by 0268F210, its cell = the menu's child; 02632BBC(cell, &target) plays
// SE_MENU_ITEM_SET, shows the floating icon with its count and moves it to `target` in 8 steps, then the cell's
// Decide pop), with our box's place as the target (layout units: centre origin, y up). False when the cursor is
// not on an item (nothing flies; the box shows the item at once).
bool g_own_flight = false;  // (game thread) our own call of 02632BBC is under way
bool start_flight(Cpu* c, uint32_t menu, int dir, uint32_t answered_idx) {
    static const uint32_t kIndexOk = GC(0x0268F210), kFly = GC(0x02632BBC);
    auto no = [](const char* why, uint32_t a = 0, uint32_t b = 0) {
        if (log_on()) LOG("[dpad-items] no flight: %s (%X, %X)", why, a, b);
        return false;
    };
    Seen rbox;
    shown_rbox(rbox);
    if (!fresh(rbox)) return no("the R box was not seen lately", uint32_t(rbox.pass), uint32_t(g_pass.load(std::memory_order_relaxed)));
    if (!guest(menu, kChildren + 8)) return no("no menu", menu);
    Cpu call = *c;
    const uint32_t idx = answered_idx;
    if (log_on()) LOG("[dpad-items] the cursor's place at the game's answer: %X", idx);
    if (idx >= 0x2E || idx >= ld32(menu + kChildren)) return no("cursor index out of range", idx, ld32(menu + kChildren));
    call = *c;
    if (!guest_call(&call, kIndexOk, {menu, idx})) return no("the menu calls the cursor's place not an item", idx);
    const uint32_t data = ld32(menu + kChildren + 4), cell = guest(data, 4 * (idx + 1)) ? ld32(data + 4 * idx) : 0;
    if (!guest(cell, 0x100) || !ld8(cell + 0xFC)) return no("no item cell", cell, guest(cell, 0x100) ? ld8(cell + 0xFC) : 0);
    static const uint32_t target = mem::host_alloc(8, 16);
    if (!target) return no("no memory for the target");
    const BoxPlace b = box_place(rbox, dir);
    const float tx = b.cx + kItemX * b.s - 640, ty = 360 - b.cy;
    uint32_t bits;
    std::memcpy(&bits, &tx, 4), st32(target, bits);
    std::memcpy(&bits, &ty, 4), st32(target + 4, bits);
    call = *c;
    g_own_flight = true;  // (hook_02632BBC: not one of the game's X / Y / R flights)
    guest_call(&call, kFly, {cell, target});
    g_own_flight = false;
    const uint64_t now = step();
    g_land[dir] = now + kFlightSteps;
    // from the cell's home (+0xA4 / +0xA8, layout units: centre origin, y up; 02632BBC starts the flight there)
    g_fly[dir] = {640.f + float(ldf32(cell + 0xA4)), 360.f - float(ldf32(cell + 0xA8)), now, kFlightSteps, 0};
    // (the game hides its icon on the step after it arrives, changeItemByKeyExit 0263137C: a margin past that)
    g_hide_float_until.store(now + kFlightSteps + kHideMargin, std::memory_order_relaxed);
    if (log_on()) LOG("[dpad-items] the item flies from place %u to the %s box (%.0f, %.0f)", idx, dir_name(dir), tx, ty);
    return true;
}

// `key` onto direction `dir` (kNone clears it): the swap with X / Y / R written as the game's own swap (the save's key
// and the play's item number, the Items screen's strip refreshed), the keys stored
Swap assign_key(Cpu* c, int dir, uint8_t key, uint32_t menu, const char* how) {
    const uint32_t info = save_info();
    if (dir < 0 || !info || g_log < 0) return Swap{};
    uint8_t xyr[3];
    for (int b = 0; b < 3; b++) xyr[b] = ld8(info + kSaveSelect + b);
    const Swap w = assign(g_keys, dir, key, xyr);
    if (w.button >= 0) {
        st8(info + kSaveSelect + w.button, w.key_for_button);
        st8(kGameInfo + kPlaySelect + w.button, item_now(info, w.key_for_button));
        const uint32_t count = guest(menu, kChildren + 8) ? ld32(menu + kChildren) : 0;
        const uint32_t data = count ? ld32(menu + kChildren + 4) : 0;
        const uint32_t strip = data && kMenuStrip < count ? ld32(data + 4 * kMenuStrip) : 0;
        if (strip) {
            Cpu call = *c;
            guest_call(&call, kStripRefresh, {strip});
        }
    }
    store_keys();
    LOG("[dpad-items] Quest Log %d: %s gets key %02X (item %02X) %s%s; keys now %s", g_log + 1, dir_name(dir), key,
        item_now(info, key), how, w.button >= 0 ? " (swapped with X / Y / R)" : "", format(g_keys).c_str());
    return w;
}
void apply_pending(Cpu* c) {
    const Pending p = g_pending;
    g_pending = Pending{};
    const uint32_t info = save_info();
    if (p.dir < 0 || !info || g_log < 0) return;
    assign_key(c, p.dir, p.key, p.menu, "by L + direction");
    if (p.key == kNone || !start_flight(c, p.menu, p.dir, p.idx)) g_land[p.dir] = 0;
    else g_fly[p.dir].item = item_now(info, p.key);
}
}  // namespace

// ---- option ----
bool dpad_items() { return g_on.load(std::memory_order_relaxed); }
void set_dpad_items(bool on) {
    g_on.store(on, std::memory_order_relaxed);
    LOG("[dpad-items] %s", on ? "on" : "off");
}

// ---- the pad reads (game thread) ----
void dpad_items_pad(input::PadState& p, bool repeat) {
    if (repeat) return;  // true 60's repeated read: the buttons of the last full read, already filtered
    std::lock_guard lk(g_mu);
    if (!g_on.load(std::memory_order_relaxed)) {
        g_menu.reset();
        g_armed = -1;
        g_prev_dirs = 0;
        g_held = 0;
        return;
    }
    const int armed = g_menu.filter(p.buttons, items_page_open());
    if (armed >= 0) {
        g_armed = armed;
        g_armed_reads = Menu::kXReads + 4;  // the X press and a few frames for the game's answer
        g_answered = false;
        if (log_on()) LOG("[dpad-items] L + %s on the Items screen: asking the game", dir_name(armed));
    } else if (g_armed >= 0 && --g_armed_reads <= 0) {
        if (!g_answered && log_on()) LOG("[dpad-items] the Items screen gave no answer (the cursor is not on an item place)");
        g_armed = -1;
    }
    const uint32_t dirs = p.buttons & kAllDirs;
    g_pressed.fetch_or(dirs & ~g_prev_dirs, std::memory_order_relaxed);
    g_prev_dirs = dirs;
    g_held.store(dirs, std::memory_order_relaxed);
}

// ---- after the game's own pad read in setStickData (game thread, each of Link's steps) ----
void dpad_items_after_input(Cpu* c, uint32_t link) {
    const uint32_t pressed = g_pressed.exchange(0, std::memory_order_relaxed);
    if (!g_on.load(std::memory_order_relaxed) || !is_link(link)) return;
    const uint32_t info = save_info();
    if (!info) return;
    const uint32_t held = g_held.load(std::memory_order_relaxed);
    // the game put something else on slot 3 itself (the Wind Waker, the boat's items): not ours any more
    const int active = g_active_key.load(std::memory_order_relaxed);
    if (active >= 0 && ld8(info + kSaveSelect + 3) != uint8_t(active)) g_active_key = -1, g_active_dir = -1;
    static const bool wanted = (play_context_want(true), true);
    (void)wanted;
    const playctx::PlayContext ctx = play_context();
    Step in;
    in.pressed = pressed;
    in.eligible = on_foot(ctx) && !fast_forward_active() && !overlay::blocks_input();
    in.fourth_ok = (ld8(kGameInfo + kButtonMode) & kFourthModeBit) && int16_t(ld16(link + kTinkleHover)) == 0;
    in.blocked = g_blocked.load(std::memory_order_relaxed);
    uint8_t items[kDirs];
    for (int d = 0; d < kDirs; d++) items[d] = item_now(info, g_keys.k[d]);
    const int d = fire(in, items);
    if (d >= 0) {
        // as setStickData does for d-pad up: the save's slot 3, the play's item, the fourth button's trigger
        st8(info + kSaveSelect + 3, g_keys.k[d]);
        st8(kGameInfo + kPlaySelect + 3, items[d]);
        st8(link + kItemTrigger, ld8(link + kItemTrigger) | kFourthTrigger);
        // the fourth button's "does the one in front take it" made again for the new item: setAtnList (023DCED4-023DCEEC,
        // from 0240D340) made it from slot 3 before this step's setStickData, so with the old item (a bottle or bait
        // meant for someone was used instead of shown on the first press after another direction)
        {
            static const uint32_t kActionBtn4 = GC(0x024EE408), kActorOf = GC(0x024EBA14);
            Cpu call = *c;
            const uint32_t entry = guest_call(&call, kActionBtn4, {ld32(link + 0x6894)});
            st32(link + 0x68A8, entry);
            if (entry) {
                call = *c;
                st32(link + 0x65C8, guest_call(&call, kActorOf, {entry}));
            }
        }
        g_active_key = g_keys.k[d];
        g_active_dir = d;
        if (log_on())
            LOG("[dpad-items] %s: item %02X (key %02X) on the fourth button, step %llu", dir_name(d), items[d], g_keys.k[d],
                (unsigned long long)step());
    }
    const int ad = g_active_dir.load(std::memory_order_relaxed);
    const uint32_t bit = ad >= 0 ? kDirBits[ad] : 0;
    if (bit && (held & bit) && in.fourth_ok && g_active_key.load() >= 0)
        st8(link + kItemButton, ld8(link + kItemButton) | kFourthTrigger);
    g_released.store(bit && (g_prev_held_step & bit) && !(held & bit), std::memory_order_relaxed);
    g_prev_held_step = held;
}

// ---- the boomerang's release word (site 023EB548, r8; quick_use.cpp's site calls this first) ----
void dpad_items_boomerang_release(Cpu* c) {
    if (!ours(c->r[31])) return;
    c->r[8] &= ~kRReleaseBit;
    if (g_released.load(std::memory_order_relaxed)) {
        c->r[8] |= kRReleaseBit;
        if (log_on()) LOG("[dpad-items] the boomerang's direction let go");
    }
}

// ---- the frame boundary (interp.cpp, every pass) ----
void dpad_items_service(Cpu* c) {
    std::lock_guard lk(g_mu);
    if (const int ms = g_slow_ms.load(std::memory_order_relaxed); ms > 0) {  // (debug: dpadslow; with the mod off too)
        g_mu.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        g_mu.lock();
    }
    if (!g_on.load(std::memory_order_relaxed)) {
        if (g_drawn) hud::store().drop(kOwner), g_drawn = false;
        g_active_key = -1, g_active_dir = -1;
        return;
    }
    static const bool wanted = (play_context_want(true), true);
    (void)wanted;
    const playctx::PlayContext ctx = play_context();
    const uint32_t info = save_info();
    const int log = info && ctx.has(playctx::kInGame) ? int(ld8(info + kDataNum)) : -1;
    if (log != g_log && log >= -1 && log <= 2) {
        load_keys(log);
        g_active_key = -1, g_active_dir = -1;
    }
    if (g_pending.dir >= 0) apply_pending(c);
    if (g_frames++ % 300 == 0) refresh_blocked();
    g_pass.fetch_add(1, std::memory_order_relaxed);
    draw(c, ctx, info, log >= 0 && items_page_open(), log >= 0 && menu_tab() >= 0);
}

// a Quest Log's initial data was built (dSv_info_c::initdata_to_card 025BAC50: an erased Quest Log, a new
// file's empty ones; a new game then loads it; story_store.cpp keeps its story area the same way): its d-pad
// choices go too. Only a set that is not empty is written, so the empty Quest Logs cost no settings write.
void dpad_items_quest_log_new(uint32_t log) {
    if (log > 2) return;
    std::lock_guard lk(g_mu);
    std::string s;
    Keys k;
    if (hostui::get(settings_key(int(log)).c_str(), s) && parse(s, k) && !(k == Keys{})) {
        hostui::set(settings_key(int(log)).c_str(), format(Keys{}));
        LOG("[dpad-items] Quest Log %u is new or erased: its d-pad choices (%s) are cleared", log + 1, s.c_str());
    }
    if (g_log == int(log)) {
        g_keys = Keys{};
        g_active_key = -1, g_active_dir = -1;
    }
}

// ---- the game's drawing (aspect.cpp's Pane::Draw hook, every pane: one byte compare for the others) ----
// The game draws its layouts for both screens (the TV and the GamePad, aspect.cpp root_on_tv): each copy is kept
// apart. In single-screen play the TV picture shows (the HUD); the menu is the GamePad's picture
// (story_notebook_page.h menu_screen), the TV's with the Pro Controller.
// (diagnostics, 17 Dec round 3: the R box was never found) the panes of interest as each hook sees them, logged
// when what is seen changes: name, screen, base position, size, the rectangle in TV units, visible
bool diag_name(const char* n) {
    return std::strstr(n, "DropSlide") || std::strstr(n, "IconSlide") || std::strstr(n, "CrossKey") ||
           !std::strncmp(n, "N_All_00", 9);
}
void diag_pane(const char* where, uint32_t pane, int screen) {
    if (!log_on()) return;
    char n[25] = {};
    std::memcpy(n, mem::ptr(pane + 0x80), 24);
    if (!diag_name(n)) return;
    Seen v;
    const bool ok = pane_seen(pane, v);
    char line[256];
    snprintf(line, sizeof line, "%s %s screen %d pane %08X vt %08X flags %02X base %u size %.0fx%.0f rect %s %.0f,%.0f %.0fx%.0f",
             where, n, screen, pane, ld32(pane + 8), ld8(pane + 0x44), ld8(pane + 0x47), (float)ldf32(pane + 0x3C),
             (float)ldf32(pane + 0x40), ok ? "ok" : "no", v.x, v.y, v.w, v.h);
    static std::mutex mu;
    static std::map<std::string, std::string> last;
    std::lock_guard lk(mu);
    std::string key = std::string(where) + n + std::to_string(screen) + std::to_string(pane);
    if (last[key] == line) return;
    last[key] = line;
    LOG("[dpad-items] diag %s", line);
}

bool dpad_items_pane(uint32_t pane, bool (*on_tv)(uint32_t root)) {
    if (!g_on.load(std::memory_order_relaxed)) return false;
    const char* n = (const char*)mem::ptr(pane + 0x80);
    if (log_on()) {
        uint32_t r = pane;
        for (int i = 0; i < 32 && guest(ld32(r + 0x0C), 0x90); i++) r = ld32(r + 0x0C);
        diag_pane("draw", pane, on_tv(r) ? 0 : 1);
    }
    int kind = -1;
    // (Round 8) the page's shades and R's Float window: as drawn (TV), for our boxes to follow them
    auto record = [&](Seen& out, bool log_change) {
        uint32_t root = pane;
        for (int i = 0; i < 32 && guest(ld32(root + 0x0C), 0x90); i++) root = ld32(root + 0x0C);
        Seen v;
        if (!on_tv(root) || !pane_seen(pane, v)) return;
        v.pass = g_pass.load(std::memory_order_relaxed);
        if (log_change && log_on()) {
            static std::map<std::string, int> last;
            const int a = int(v.fade * v.own * 255 + 0.5f);
            if (last[n] != a) {
                last[n] = a;
                // its vertex colours (pic1: +0xA0.. on the console's panes is not settled; the four words after the
                // pane's size are logged for the shade's colour)
                LOG("[dpad-items] diag %s alpha %d (own %.2f, fade %.2f), words %08X %08X %08X %08X", n, a, v.own, v.fade,
                    ld32(pane + 0xD4), ld32(pane + 0xD8), ld32(pane + 0xDC), ld32(pane + 0xE0));
            }
        }
        std::lock_guard lk(g_seen_mu);
        out = v;
    };
    if (n[0] == 'P' && n[2] == 'I' && !std::strncmp(n, "P_ItemMask_00", 24)) return record(g_item_mask, true), false;
    if (n[0] == 'P' && n[2] == 'B' && !std::strncmp(n, "P_BagItemMask_00", 24)) return record(g_bag_mask, true), false;
    if (n[0] == 'W' && n[2] == 'R' && !std::strncmp(n, "W_RDropSlideFloat_00", 24)) {
        record(g_rfloat, false);
        return false;
    }
    if (n[0] == 'W' && n[2] == 'Y' && !std::strncmp(n, "W_YDropSlideFloat_00", 24)) return record(g_yfloat, false), false;
    if (n[0] == 'L' && n[2] == 'A' && !std::strncmp(n, "L_Arrow_00", 24) && ldf32(pane + 0x3C) == 168.f) {
        g_arrow_part.store(pane, std::memory_order_relaxed);
        record(g_arrow_box, false);
        return false;
    }
    if (n[0] == 'W' && n[2] == 'X' && !std::strncmp(n, "W_XDropSlideFloat_00", 24)) return record(g_xfloat, false), false;
    if (n[0] == 'C') {
        if (!std::strncmp(n, "CrossKeyBtn_00", 24)) kind = 0;
    } else if (n[0] == 'P' && n[2] == 'B') {
        // the Wind Waker on the d-pad (its child): kept in place when the d-pad is lowered (dpad_items_hud_shift)
        if (!std::strncmp(n, "P_Baton_00", 24) && ld32(pane + 0x0C) == g_cross_pane.load(std::memory_order_relaxed))
            g_baton_pane.store(pane, std::memory_order_relaxed);
        return false;
    } else if (n[0] == 'W' && n[2] == 'R') {
        if (!std::strncmp(n, "W_RDropSlide_00", 24)) kind = 1;
    } else if ((n[0] == 'P' || n[0] == 'T') && (!std::strncmp(n, "P_ZR_00", 24) || !std::strncmp(n, "T_CommandZR_00", 24))) {
        // the HUD's ZR plate and word (Round 7: the bow's L line goes under them)
        uint32_t root = pane;
        for (int i = 0; i < 32 && guest(ld32(root + 0x0C), 0x90); i++) root = ld32(root + 0x0C);
        Seen v;
        if (!on_tv(root) || !pane_seen(pane, v)) return false;
        v.pass = g_pass.load(std::memory_order_relaxed);
        std::lock_guard lk(g_seen_mu);
        (n[0] == 'P' ? g_zr_plate : g_zr_word) = v;
        return false;
    } else if (n[0] == 'N' && n[2] == 'D') {
        // the Y / X / R strip (IconSlideArea_00's N_DropSlide_00): its layout's root moved down (dpad_items_hud_shift)
        if (!std::strncmp(n, "N_DropSlide_00", 24) && guest(ld32(pane + 0x0C), 0x90)) {
            uint32_t root = pane;
            for (int i = 0; i < 32 && guest(ld32(root + 0x0C), 0x90); i++) root = ld32(root + 0x0C);
            g_strip_pane[on_tv(root) ? 0 : 1].store(ld32(pane + 0x0C), std::memory_order_relaxed);
        }
        return false;
    }
    if (kind < 0) return false;
    uint32_t root = pane;
    for (int i = 0; i < 32 && guest(ld32(root + 0x0C), 0x90); i++) root = ld32(root + 0x0C);
    const bool tv = on_tv(root);
    if (kind == 0 && !tv) return false;  // (the GamePad's HUD copy)
    if (kind == 0) g_cross_pane.store(pane, std::memory_order_relaxed);
    Seen* s = kind == 0 ? &g_cross : &g_rbox[tv ? 0 : 1];
    Seen v;
    if (!pane_seen(pane, v)) return false;
    v.pass = g_pass.load(std::memory_order_relaxed);
    std::lock_guard lk(g_seen_mu);
    *s = v;
    return false;
}

// Round 7 (the owner): the X / Y / R boxes glow yellow while an item travels to them (as their yellow highlight), the d-pad's
// blue. The game's glows are the boxes' windows (IconSlideArea_00.bflyt): W_?DropSlideSwich_00 (the "Switch" animation:
// shown while an item flies to the box; vertex colours top 00D7FFFF, bottom 006FFFE6) and W_?DropSlideFloat_00 (the
// "Float" animation, a touch drag over the box: 00D7FFFF, its pane alpha 150-220). Their colours, found in the window
// pane as those four words, are held yellow (top the grid's FFE100, bottom FFAA00, the alphas kept) for the draw.
void dpad_items_recolour(uint32_t pane, std::vector<shared_patch::Held>& held) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    const char* n = (const char*)mem::ptr(pane + 0x80);
    if (n[1] != '_' || (n[2] != 'Y' && n[2] != 'X' && n[2] != 'R')) return;
    // and the button's own glow in the box (P_?Glow_00, shown with the Switch window: top 0004FFC8, bottom 006FFF64)
    const bool button = n[0] == 'P' && !std::strncmp(n + 3, "Glow_00", 21);
    const bool window = n[0] == 'W' && !std::strncmp(n + 3, "DropSlide", 9);
    const bool swich = window && !std::strncmp(n + 12, "Swich_00", 12), flt = window && !std::strncmp(n + 12, "Float_00", 12);
    if (!swich && !flt && !button) return;
    static std::atomic<int> found[3] = {-1, -1, -1};  // the colours' offset in the pane, once found
    const int k = swich ? 0 : flt ? 1 : 2;
    auto cyan = [](uint32_t w) {
        w &= 0xFFFFFF00u;
        return w == 0x00D7FF00u || w == 0x006FFF00u || w == 0x0004FF00u;
    };
    int at = found[k].load(std::memory_order_relaxed);
    if (at < 0 || !cyan(ld32(pane + uint32_t(at)))) {
        at = -1;
        for (uint32_t off = 0xA0; off + 16 <= 0x200 && at < 0; off += 4)
            if (cyan(ld32(pane + off)) && cyan(ld32(pane + off + 4)) && cyan(ld32(pane + off + 8)) && cyan(ld32(pane + off + 12)))
                at = int(off);
        if (at < 0) return;
        if (found[k].exchange(at) != at && log_on())
            LOG("[dpad-items] the %s's colours at +0x%X: drawn yellow", swich ? "Switch window" : flt ? "Float window" : "button glow", at);
    }
    for (uint32_t i = 0; i < 4; i++) {
        const uint32_t a = pane + uint32_t(at) + 4 * i, w = ld32(a);
        if (!cyan(w)) continue;
        shared_patch::hold_value(held, a, 4, ((w & 0xFFFFFF00u) == 0x006FFF00u ? kGlowYellowLow : kGlowYellow) | (w & 0xFF));
    }
}

// Round 8 (the owner: "the yellow glow currently draws over the button picture; draw the button above the glow"): the
// strip's buttons P_Y_00 / P_X_00 / P_R_00 have their glow P_?Glow_00 as a child, drawn after (over) the button. The
// glow is drawn just before its button instead (aspect.cpp hook_02877100), when it is shown.
uint32_t dpad_items_glow_first(uint32_t pane) {
    if (!g_on.load(std::memory_order_relaxed)) return 0;
    const char* n = (const char*)mem::ptr(pane + 0x80);
    if (n[0] != 'P' || n[1] != '_' || (n[2] != 'Y' && n[2] != 'X' && n[2] != 'R') || std::strncmp(n + 3, "_00", 21) != 0) return 0;
    const uint32_t parent = ld32(pane + 0x0C);
    if (!parent || (parent != g_strip_pane[0].load(std::memory_order_relaxed) && parent != g_strip_pane[1].load(std::memory_order_relaxed)))
        return 0;
    const uint32_t sentinel = pane + 0x14;
    uint32_t child = ld32(sentinel);
    for (int guard = 0; child && child != sentinel && guard < 16 && guest(child, 0x90); guard++, child = ld32(child)) {
        const char* m = (const char*)mem::ptr(child + 0x80);
        if (m[0] == 'P' && m[2] == n[2] && !std::strncmp(m + 3, "Glow_00", 21)) return (ld8(child + 0x44) & 1) ? child : 0;
    }
    return 0;
}

bool dpad_items_log_on() { return log_on(); }

// an hdMenuItem_c's (a grid cell's, or the floating icon's) root pane: its layout (+0x44) -> +4 -> +0xC
uint32_t item_root(uint32_t obj) {
    const uint32_t lyt = guest(obj, 0x48) ? ld32(obj + 0x44) : 0;
    const uint32_t inner = guest(lyt, 8) ? ld32(lyt + 4) : 0;
    return guest(inner, 0x10) ? ld32(inner + 0xC) : 0;
}
bool dpad_items_hide_pane(uint32_t pane) {
    if (step() >= g_hide_float_until.load(std::memory_order_relaxed)) return false;
    static const uint32_t kMenuIcon = GD(0x101F5578);  // sMenuIcon, the Items screen's floating icon
    return pane && pane == item_root(ld32(kMenuIcon));
}

// The grid's highlight for d-pad items (Round 4, the owner: light blue, the ITEMS tab's, for the second set; X / Y / R
// keep the game's yellow). The game shows a cell's P_ItemNow_00 (BtnItemIcon_00: its material's white colour FFE100FF,
// the yellow) while 02632754(cell, key) says the key is on X, Y or R (select items +0x29..+0x2B; the bags by their
// slots: key 4 the spoils 0x18-0x1F, 0x0B the bait 0x24-0x2B, 0x12 the delivery bag 0x30-0x37); 0263286C each frame
// and 026327E8 at once play Decide (shown, alpha 180) or Cancel by it. Here it also says yes for our keys, and the
// cell's root is noted so its P_ItemNow_00 is drawn in blue (button_glyphs.cpp hook_02874D54).
std::array<std::atomic<uint32_t>, 64> g_blue_roots{};
bool key_on_dpad(uint8_t key) {
    if (key == kNone) return false;
    const uint32_t blocked = g_blocked.load(std::memory_order_relaxed);
    for (int d = 0; d < kDirs; d++) {
        const uint8_t k = g_keys.k[d];
        if (k == kNone || (blocked & (1u << d))) continue;
        if (k == key || (key == 0x04 && k >= 0x18 && k <= 0x1F) || (key == 0x0B && k >= 0x24 && k <= 0x2B) ||
            (key == 0x12 && k >= 0x30 && k <= 0x37))
            return true;
    }
    return false;
}
void note_blue(uint32_t root, bool blue) {
    if (!root) return;
    int free = -1;
    for (int i = 0; i < int(g_blue_roots.size()); i++) {
        const uint32_t r = g_blue_roots[i].load(std::memory_order_relaxed);
        if (r == root) {
            if (!blue) g_blue_roots[i].store(0, std::memory_order_relaxed);
            return;
        }
        if (!r && free < 0) free = i;
    }
    if (blue && free >= 0) {
        g_blue_roots[free].store(root, std::memory_order_relaxed);
        if (log_on()) LOG("[dpad-items] grid cell root %08X: a d-pad item (blue highlight)", root);
    }
}
bool dpad_items_blue_root(uint32_t root) {
    if (!root || !g_on.load(std::memory_order_relaxed)) return false;
    for (const auto& r : g_blue_roots)
        if (r.load(std::memory_order_relaxed) == root) return true;
    return false;
}

// ---- one button per item (Round 6, the owner): the game's X / Y / R write (assignItemSlot 02714B0C) ----
// hdIngameUi_c::assignItemSlot(slot, key) is the one place the Items screen puts a key on X / Y / R, by button and by
// touch drop (hd_scene_ingame_ui.cpp:1525-1545); it swaps only among X / Y / R. A key that is on a d-pad direction
// moves off it: the direction is left empty (Round 7, the owner: the button an item came from is left blank, all seven
// alike; hook_02714B0C does the same for the game's own X / Y / R swap).
void after_xyr_assign(uint32_t slot, uint8_t key, uint8_t previous) {
    if (!g_on.load(std::memory_order_relaxed) || slot > 2 || key == kNone || key == previous) return;
    std::lock_guard lk(g_mu);
    bool changed = false;
    for (int d = 0; d < kDirs; d++)
        if (g_keys.k[d] == key) {
            g_keys.k[d] = kNone;
            changed = true;
            LOG("[dpad-items] key %02X put on %c: %s left empty", key, "XYR"[slot], dir_name(d));
        }
    if (changed) store_keys();
}

// the Items screen's strip shown again from the save (after a button emptied)
void refresh_strip(Cpu* c) {
    const uint32_t menu = g_last_menu.load(std::memory_order_relaxed);
    const uint32_t count = guest(menu, kChildren + 8) ? ld32(menu + kChildren) : 0;
    const uint32_t data = count ? ld32(menu + kChildren + 4) : 0;
    const uint32_t strip = guest(data, 4 * (kMenuStrip + 1)) && kMenuStrip < count ? ld32(data + 4 * kMenuStrip) : 0;
    if (!strip) return;
    Cpu call = *c;
    guest_call(&call, kStripRefresh, {strip});
}

// The drop box of a touch drag on the Items screen (findTarget, after the game's choice): the game takes the nearest
// box whose receiver accepts the dragged icon's, so an icon dropped on the d-pad's right box (just above R's) went to
// R, its hit pane B_R_00 reaching 26 units above the box (IconSlideArea_00.bflyt: 128 high, 14 up, round a 106 box).
// Here only a box under the finger counts: on one of the d-pad's boxes, none of the game's (the drop ends in
// finishFloatSelection: touch_drop); else the game's choice if the finger is on it (its receiver's Contains, the
// test a touch-down makes), else another receiver that takes the drop and has the finger, else none (the icon goes
// home). The receiver list: the manager's (+4 first; nodes +4 next, +8 receiver); a receiver's vtable +0x14 (Contains,
// f1 f2 the point), +0x3C (Accepts), +0x4C (CanDrop); the manager's focus +0x7C, grab +0x80, finger +0x90 / +0x94
// (hd_input_eventmgr.h, 02616020 touchMove: the point it takes before calling this).
void finger_target(Cpu* c, uint32_t mgr) {
    if (!guest(mgr, 0xA0) || !items_page_open()) return;
    const uint32_t focus = ld32(mgr + 0x7C), grab = ld32(mgr + 0x80);
    if (!guest(focus, 0x1C) || !grab) return;
    const float fx = float(ldf32(mgr + 0x90)), fy = float(ldf32(mgr + 0x94));
    const uint32_t best = c->r[3];
    Seen rbox;
    shown_rbox(rbox);
    if (fresh(rbox))
        for (int d = 0; d < kDirs; d++) {
            const BoxPlace b = box_place(rbox, d);
            if (on_box(b, fx, fy)) {
                if (best && log_on()) LOG("[dpad-items] the finger on the %s box: not the game's box %08X", dir_name(d), best);
                c->r[3] = 0;
                return;
            }
        }
    auto fn = [](uint32_t r, uint32_t slot) { const uint32_t vt = ld32(r + 0x14); return guest(vt, 0x58) ? ld32(vt + slot) : 0; };
    auto contains = [&](uint32_t r) {
        const uint32_t f = fn(r, 0x14);
        if (!f) return false;
        Cpu call = *c;
        call.f[1].ps0 = fx, call.f[2].ps0 = fy;
        return guest_call(&call, f, {r}) != 0;
    };
    if (best && contains(best)) return;
    uint32_t pick = 0;
    int n = 0;
    for (uint32_t node = ld32(mgr + 4); node != mgr && guest(node, 0x10) && n < 256 && !pick; node = ld32(node + 4), n++) {
        const uint32_t r = ld32(node + 8);
        if (r == focus || !guest(r, 0x1C)) continue;
        const uint32_t can_drop = fn(r, 0x4C), accepts = fn(r, 0x3C);
        if (!can_drop || !accepts) continue;
        Cpu call = *c;
        if (!guest_call(&call, can_drop, {r})) continue;
        call = *c;
        if (!guest_call(&call, accepts, {r, focus})) continue;
        if (contains(r)) pick = r;
    }
    if (pick != best && log_on()) LOG("[dpad-items] the finger at (%.0f, %.0f): drop box %08X, not %08X", fx, fy, pick, best);
    c->r[3] = pick;
}

// ---- touch: an item dragged onto a d-pad box (Round 6) ----
// The game's drop targets are its three boxes' receivers (hdIconSlideArea_c::createHitPanes 0266F874); a drop with no
// box under it ends in hdMenuItem_c::finishFloatSelection (0263198C: the icon goes back home). There, when the dragged
// icon's place (the cell's mPoints[0], +0xB4, layout units) is inside one of our boxes, the item goes on that
// direction and the cell flies there as the game's own drop does (beginDragSelection 026318BC: its Drag state, then
// Decide with the touch sound), our icon drawn over the boxes.
bool touch_drop(Cpu* c) {
    if (!g_on.load(std::memory_order_relaxed) || !items_page_open()) return false;
    const uint32_t cell = c->r[3];
    if (!guest(cell, 0x100) || !ld8(cell + 0xFC)) return false;
    const uint8_t key = uint8_t(ld32(cell + 0xF4));  // mAnimationSlot: the key X / Y / R would take
    if (key == kNone || key == 0x04 || key == 0x0B || key == 0x12 || key_offset(key) < 0) return false;  // (not the bags)
    Seen rbox;
    shown_rbox(rbox);
    if (!fresh(rbox)) return false;
    // the finger's place at the release (Round 7: the box under the finger), else the dragged icon's
    const bool finger = g_drag_step + 2 >= step();
    const float px = finger ? g_drag_x : float(ldf32(cell + 0xB4)), py = finger ? g_drag_y : float(ldf32(cell + 0xB8));
    int hit = -1;
    BoxPlace at;
    for (int d = 0; d < kDirs && hit < 0; d++) {
        const BoxPlace b = box_place(rbox, d);
        if (on_box(b, px, py)) hit = d, at = b;
    }
    if (log_on()) LOG("[dpad-items] touch let go at (%.0f, %.0f) (%s): %s", px, py, finger ? "the finger" : "the icon",
                      hit >= 0 ? dir_name(hit) : "no d-pad box");
    if (hit < 0) return false;
    std::lock_guard lk(g_mu);
    const uint32_t info = save_info();
    if (!info || g_log < 0) return false;
    assign_key(c, hit, key, g_last_menu.load(std::memory_order_relaxed), "by a touch drop");
    static const uint32_t target = mem::host_alloc(8, 16), kBeginDrag = GC(0x026318BC);
    const float tx = at.cx + kItemX * at.s - 640, ty = 360 - at.cy;
    uint32_t bits;
    std::memcpy(&bits, &tx, 4), st32(target, bits);
    std::memcpy(&bits, &ty, 4), st32(target + 4, bits);
    Cpu call = *c;
    guest_call(&call, kBeginDrag, {cell, cell + 0xB4, target});
    const uint64_t now = step();
    g_land[hit] = now + kDropSteps;
    g_fly[hit] = {640 + px, 360 - py, now, kDropSteps, item_now(info, key)};
    g_hide_float_until.store(now + kDropSteps + kHideMargin, std::memory_order_relaxed);
    return true;
}

bool dpad_items_strip_shift(uint32_t pane, float& right, float& down);
// Round 9 (the owner: "the L Switch Arrow line feels out of place and a bit in your face. Make it compact: the arrow icon
// about 25% smaller, sitting just to the left of ZR; the L plate aligned with the top of that icon; Switch Arrow
// underneath"): while the bow is aimed, the arrow box (Main_00 L_Arrow_00 at layout (382, 300), its icon 68 x 67) is
// drawn at 0.75 (51 x 50) with its right edge 6 units left of the ZR plate (TV (1202, 45), 45 x 43: ZeldaSW2 17 Dec r7
// log "the bow's L line: ZR plate"), centred on the plate: its centre at TV (1148, 45) = layout (508, 315), so 126
// right and 15 up (calculated: 1202 - 22.5 - 6 - 25.5 = 1148; 1148 - 640 = 508; 360 - 45 = 315)
constexpr float kArrowRight = 126, kArrowUp = 15, kArrowScale = 0.75f;
std::atomic<float> g_arrow_dx{0}, g_arrow_dy{0};  // (debug server "aima DX DY") tuning, layout units
// Round 10: moved whenever Aim with ZR is on, not only while aimed. The part is drawn every frame (its own animation
// shows and hides it; ZeldaSW2 17 Dec r10a log: "arrow box shown" once at the start, never again), and it fades in a
// little before Link's aim state (boat: 89 -> 8D): the fire arrow's flames, placed as it comes in, stayed at the
// game's spot beside "Switch Arrow" (boat_aims.png), and on the way out the box went back there as it faded
// The move written into the part itself (translation +0x1C/+0x20, y up; scale +0x34/+0x38), not held for the
// calculation only: the fire arrow's flames as an aim starts are placed by the game from the part's own place, not
// from its drawn matrix (round 10, ZeldaSW2 17 Dec fr_boat.png: with the box moved all along they still came at the
// game's spot). The layout's own values are kept per part and put back when Aim with ZR is off. Main_00 animates
// neither (its animations: CounterPos, MagicPos, Visible, HeartPos, HeartBig, SwimTimePos).
// (The flames still came at the game's spot: the game reads P_Arrow_00's place once, at screen setup; see
// dpad_items_arrow_pane below.)
float g_arrow_base_x = 0, g_arrow_base_y = 0, g_arrow_base_sx = 1;  // the part's own place and scale (written once, game thread)
bool dpad_items_hud_scale(uint32_t pane, float&) {
    if (!pane || pane != g_arrow_part.load(std::memory_order_relaxed)) return false;
    static uint32_t base_pane = 0;
    static float bx = 0, by = 0, bsx = 1, bsy = 1;
    if (pane != base_pane) {
        base_pane = pane;
        bx = float(ldf32(pane + 0x1C)), by = float(ldf32(pane + 0x20)), bsx = float(ldf32(pane + 0x34)), bsy = float(ldf32(pane + 0x38));
        g_arrow_base_x = bx, g_arrow_base_y = by, g_arrow_base_sx = bsx;
        if (log_on()) LOG("[dpad-items] the bow's arrow box: layout place (%.1f, %.1f), scale %.2f", bx, by, bsx);
    }
    const bool on = g_on.load(std::memory_order_relaxed) && aim_controls();
    const float x = on ? bx + kArrowRight - std::max(0.f, g_arrow_extra.load()) + g_arrow_dx.load() : bx;
    const float y = on ? by + kArrowUp - g_arrow_dy.load() : by;
    const float sx = on ? bsx * kArrowScale : bsx, sy = on ? bsy * kArrowScale : bsy;
    if (float(ldf32(pane + 0x1C)) != x || float(ldf32(pane + 0x20)) != y || float(ldf32(pane + 0x34)) != sx) {
        stf32(pane + 0x1C, x), stf32(pane + 0x20, y), stf32(pane + 0x34, sx), stf32(pane + 0x38, sy);
        st8(pane + 0x44, ld8(pane + 0x44) | 0x10);
    }
    return false;
}
// Round 10: the fire, ice and light arrows' flames. The game reads P_Arrow_00's place once, when the HUD is set up,
// and creates the flames there at each aim (ZeldaSW2 17 Dec r10flame.log: "P_Arrow_00<L_Arrow_00 at 382.0/300.0" at
// frame 1828, the load; "HUD emitter ... id 02E1 group 7 at 382.0/300.0 (pane P_Arrow_00)" at frame 5857, the re-aim;
// foot_flame.png: the flames beside "Switch Arrow"). P_Arrow_01's place is read live during the roll (508.0/315.0,
// moved). So aspect.cpp notes, for each place read from a picture in the box, whether the box was moved then, and
// draws an emitter placed from an unmoved read where the moved box puts that point (live + scale x (place - layout's)),
// at the box's scale. Not the picture's live place: P_Arrow_00 slides 40 left with each change (ArrowChange), and the
// flames went there, 30 units left of the box (r10flame3.log: "P_Arrow_00 live 478.0/315.0" at the re-aim).
bool dpad_items_arrow_part(uint32_t pane, float& gx, float& gy, float& mx, float& my, float& scale) {
    const uint32_t part = g_arrow_part.load(std::memory_order_relaxed);
    if (!pane || !part || ld32(pane + 0x0C) != part || g_arrow_base_sx == 0) return false;
    gx = float(ldf32(part + 0x48 + 12)), gy = float(ldf32(part + 0x48 + 28));
    mx = float(ldf32(part + 0x1C)) - g_arrow_base_x, my = float(ldf32(part + 0x20)) - g_arrow_base_y;
    scale = float(ldf32(part + 0x34)) / g_arrow_base_sx;
    return true;
}
bool dpad_items_hud_shift(uint32_t pane, float& right, float& down) {
    if (dpad_items_strip_shift(pane, right, down)) return true;
    if (!pane || g_hud_layout.load(std::memory_order_relaxed) != 1 || !g_on.load(std::memory_order_relaxed)) return false;
    if (pane == g_cross_pane.load(std::memory_order_relaxed)) return right = 0, down = kLower, true;
    if (pane == g_baton_pane.load(std::memory_order_relaxed)) return right = 0, down = -kLower, true;
    return false;
}
// the Y / X / R strip moved down (Round 7; aspect.cpp hook_028766CC: layout units, y down there)
bool dpad_items_strip_shift(uint32_t pane, float& right, float& down) {
    if (!pane || !g_on.load(std::memory_order_relaxed)) return false;
    if (pane != g_strip_pane[0].load(std::memory_order_relaxed) && pane != g_strip_pane[1].load(std::memory_order_relaxed)) return false;
    right = 0, down = g_strip_down.load(std::memory_order_relaxed);
    return down != 0;
}
void set_dpad_items_l_line(float dx, float dy) {
    g_l_dx.store(dx), g_l_dy.store(dy);
    LOG("[dpad-items] the bow's L line moved by (%.1f, %.1f)", dx, dy);
}
void set_dpad_items_arrow(float dx, float dy) {
    g_arrow_dx.store(dx), g_arrow_dy.store(dy);
    LOG("[dpad-items] the bow's arrow box moved by (%.1f, %.1f)", dx, dy);
}
void set_dpad_items_strip_down(float units) {
    g_strip_down.store(std::clamp(units, -60.f, 60.f), std::memory_order_relaxed);
    LOG("[dpad-items] the Y / X / R strip %.1f units lower", g_strip_down.load());
}
void set_dpad_items_slow(int ms) {
    g_slow_ms.store(std::clamp(ms, 0, 3000), std::memory_order_relaxed);
    LOG("[dpad-items] slow motion: %d ms a pass", g_slow_ms.load());
}
void set_dpad_items_smooth(bool on) {
    g_stock_smooth.store(on, std::memory_order_relaxed);
    LOG("[dpad-items] X / Y / R flights: %s", on ? "drawn as the d-pad's" : "the game's own");
}
void set_dpad_items_hud_layout(int layout) {
    g_hud_layout.store(layout == 1 ? 1 : 0, std::memory_order_relaxed);
    LOG("[dpad-items] HUD layout %s", layout == 1 ? "B (the d-pad lowered)" : "A (the items in, over their buttons)");
}
// (diagnostics) every pane's matrix calculation (aspect.cpp hook_028766CC), after it: the panes of interest
void dpad_items_pane_calc(uint32_t pane) {
    if (!g_on.load(std::memory_order_relaxed) || !log_on()) return;
    diag_pane("calc", pane, -1);
}

// the menu's A / B prompts go to the bottom right on the Items and MAP tabs (button_glyphs.cpp calculate_parts),
// out of the band where the d-pad's boxes are
// On the Items tab (the owner, round 4: low at the right, just above the paper's bottom line) and on MAP the same (round 6,
// The owner: he looked, and it keeps clear of the compass).
bool dpad_items_prompts_down() { return g_on.load(std::memory_order_relaxed) && menu_tab() >= 0; }
int dpad_items_menu_tab() { return g_on.load(std::memory_order_relaxed) ? menu_tab() : -1; }
// the HUD's d-pad drawn as the Switch's four buttons (button_glyphs.cpp hook_02874D54: CrossKeyBtn_00's picture)
bool dpad_items_switch_dpad() { return g_on.load(std::memory_order_relaxed); }

void dpad_items_reset() {
    std::lock_guard lk(g_mu);
    g_menu.reset();
    g_armed = -1;
    g_answered = false;
    g_pending = Pending{};
    g_pressed = 0;
    g_active_key = -1, g_active_dir = -1;
    g_released = false;
    g_log = -1;  // the keys are read again for the Quest Log the state has
    if (g_drawn) hud::store().drop(kOwner), g_drawn = false;
}
}  // namespace mods

// Worn items on a d-pad direction (Round 4: the Magic Armor alone on the d-pad did nothing). daPy_lk_c::execute
// (0240CDD0) takes the Iron Boots' and the Magic Armor's "worn" flags off each step when the item is on none of X / Y / R
// (play select slots 0..2; d_a_player_main_04.cpp:4064-4068): the armor put on by the fourth button lasted one step.
// At the two stores (the flag already cleared in the register) it is kept when the item is on one of our directions,
// so it stays on while assigned there and goes off when taken off the d-pad (or the mod is off), as for X / Y / R.
namespace mods {
bool on_dpad(uint32_t link, uint8_t item) {
    if (!g_on.load(std::memory_order_relaxed) || !is_link(link)) return false;
    const uint32_t info = save_info();
    const uint32_t blocked = g_blocked.load(std::memory_order_relaxed);
    for (int d = 0; d < kDirs; d++)
        if (!(blocked & (1u << d)) && item_now(info, g_keys.k[d]) == item) return true;
    return false;
}
}  // namespace mods
// 0240D038 stw r0, 0x3B8(r31): the Iron Boots (0x29, flag 0x02000000) taken off. The game skips the armor's check in
// that step (else if); when the boots stay, that check is made here as the game makes it (slots 0..2, then ours).
// (Link from gameInfo, not r31: the translation need not have r31 in c at a site; daPy_lk_c is Link's class alone)
extern "C" void site_0240D038(Cpu* c) {
    const uint32_t link = ld32(mods::kGameInfo + mods::kPlayer);
    if (!mods::on_dpad(link, 0x29)) return;
    c->r[0] |= 0x02000000u;
    static const uint32_t kInfo = GD(0x1046F0B0);
    const uint32_t f1 = ld32(link + 0x3BC);
    if (!(f1 & 1)) return;
    for (uint32_t s = 0; s < 3; s++)
        if (ld8(kInfo + 0x5BBB + s) == 0x2A) return;
    if (!mods::on_dpad(link, 0x2A)) st32(link + 0x3BC, f1 & ~1u);
}
// 0240D09C stw r9, 0x3BC(r31): the Magic Armor (0x2A, flag 1) taken off
extern "C" void site_0240D09C(Cpu* c) {
    if (mods::on_dpad(ld32(mods::kGameInfo + mods::kPlayer), 0x2A)) c->r[9] |= 1u;
}

// ---- Game code that takes X / Y / R for the only item buttons (the owner, 17 Dec: round 5 items 1 to 3) ----
// Some of the game's item code stops at a button past R (`btn > 2`) or maps the fourth button to R. Where the code
// reads and writes only that button's own slots (the save's select key, save info + 0x29 + btn, and the play's select
// item, gameInfo + 0x5BBB + btn), it is run for the fourth button as for R: slot 3 swapped into R's place for the call
// and back after it, so whatever the game did to "R" lands on the fourth button and R's own item is untouched.
namespace mods {
void swap_r_and_fourth() {
    const uint32_t info = save_info();
    if (!info) return;
    auto swap = [](uint32_t a, uint32_t b) {
        const uint8_t x = ld8(a);
        st8(a, ld8(b)), st8(b, x);
    };
    swap(info + kSaveSelect + 2, info + kSaveSelect + 3);
    swap(kGameInfo + kPlaySelect + 2, kGameInfo + kPlaySelect + 3);
}
}  // namespace mods
// dSv_player_bag_item_c::setBaitItemEmpty(this, btn) 025B6DA0: the bait thrown (procFoodThrow, 08.cpp:251, with
// mReadyItemBtn) counted down, the slot emptied at 0; `if (btn > 2) return` (025B6DB8) left bait from the d-pad never
// used up. Its body (and setBaitItemChange 025B6AB0, which it calls) touches only that button's slots, the bag's count
// (save + 0xC4 + slot), the inventory and play + 0x5BC7 / 0x5BC8 (read in the translated code): run as for R.
namespace {
// (btn, ...) with `if (btn > 2) return`: for btn 3, run as for R
void button_as_r(Cpu* c, void (*orig)(Cpu*), const char* what) {
    if (c->r[4] != 3 || !mods::dpad_items()) return orig(c);
    mods::swap_r_and_fourth();
    c->r[4] = 2;
    orig(c);
    mods::swap_r_and_fourth();
    if (mods::dpad_items_log_on()) LOG("[dpad-items] %s for the d-pad's button: run as for R", what);
}
// (item) with the shown item's button from the talk event (talkItemButton, d_save_local.h:45-50: mTalkButton 1..3 to
// X / Y / R, the fourth button's 4 to none: nothing taken). For 4: run as for 3 (R), slot 3 in R's place.
constexpr uint32_t kTalkButton = 0x52B0;  // gameInfo: play.mEvtCtrl.mTalkButton (1 X, 2 Y, 3 R, 4 the fourth)
void talk_as_r(Cpu* c, void (*orig)(Cpu*), const char* what) {
    static const uint32_t kInfo = GD(0x1046F0B0);
    if (ld8(kInfo + kTalkButton) != 4 || !mods::dpad_items()) return orig(c);
    st8(kInfo + kTalkButton, 3);
    mods::swap_r_and_fourth();
    orig(c);
    mods::swap_r_and_fourth();
    st8(kInfo + kTalkButton, 4);
    if (mods::dpad_items_log_on()) LOG("[dpad-items] %s shown from the d-pad: run as for R", what);
}
}  // namespace
extern "C" void hook_025B6DA0(Cpu* c) { button_as_r(c, f_025B6DA0_orig, "bait thrown (setBaitItemEmpty)"); }
// setBaitItemChange(btn, item) 025B6AB0 and setReserveItemChange(btn, item) 025B7278 (the delivery bag: the merchants'
// trades through setReserveItemEmpty(btn) 025B7568, procNotUse 0241F924): the same `btn > 2` (025B6AD8, 025B72A0)
extern "C" void hook_025B6AB0(Cpu* c) { button_as_r(c, f_025B6AB0_orig, "bait changed (setBaitItemChange)"); }
extern "C" void hook_025B7278(Cpu* c) { button_as_r(c, f_025B7278_orig, "delivery bag changed (setReserveItemChange)"); }
// the given item taken away: setReserveItemChange(item) 025B6F14 (letters and trade items to the postbox, Beedle, the
// auction, the merchants...), setBaitItemChange(item) 025B6638 and setBaitItemEmpty() 025B6994 (bait, the Hyoi Pear
// to the seagull), setEquipBottleItemIn(item) 025B58C0 (a bottle given: through setEquipBottleItemEmpty() 025B5C4C)
extern "C" void hook_025B6F14(Cpu* c) { talk_as_r(c, f_025B6F14_orig, "a delivery bag item"); }
extern "C" void hook_025B6638(Cpu* c) { talk_as_r(c, f_025B6638_orig, "bait (change)"); }
extern "C" void hook_025B6994(Cpu* c) { talk_as_r(c, f_025B6994_orig, "bait (used)"); }
extern "C" void hook_025B58C0(Cpu* c) { talk_as_r(c, f_025B58C0_orig, "a bottle"); }
// The player code's own "talk button to item button" that sends the fourth button's 4 to R (2), at the call that takes
// the button in r4: the bait thrown in a talk (procFoodThrow 0243F638, 08.cpp:243-249), the bottle emptied for someone
// (dProcBottleOpenFairy 0242573C, 06.cpp:547-551; procBottleOpen 0243E3D8, 07.cpp:4996-5002: R's bottle was emptied)
// and the Hyoi Pear set out (procFoodSet_init 023EEBF8, 03.cpp:486-491). There: the fourth button's own (3).
static void talk_button_site(Cpu* c, const char* what) {
    static const uint32_t kInfo = GD(0x1046F0B0);
    if (!mods::dpad_items() || ld8(kInfo + 0x52B0) != 4 || c->r[4] != 2) return;
    c->r[4] = 3;
    if (mods::dpad_items_log_on()) LOG("[dpad-items] %s for the d-pad's button: its own slot, not R's", what);
}
extern "C" void site_0243F638(Cpu* c) { talk_button_site(c, "bait thrown in a talk"); }
extern "C" void site_0242573C(Cpu* c) { talk_button_site(c, "a bottle opened for someone"); }
extern "C" void site_0243E3D8(Cpu* c) { talk_button_site(c, "a bottle emptied for someone"); }
extern "C" void site_023EEBF8(Cpu* c) { talk_button_site(c, "the Hyoi Pear set out"); }
// dEvent_manager_c::photoCheck 02540024 (d_event.cpp:615-628, the HUD each frame): only the show types 6..8 (X, Y, R:
// l_itemButton {0,1,2} at 1004D874) with the Picto Box become a photo event, so the Picto Box shown from the d-pad (type
// 9) never opened the picture choice. Type 9 taken as 8 for the range check (02540060, r0), its button 3 (02540078,
// r31: the table gave R's 2).
// (the second site reads the note of the first: only r31 is written to c for it, so r30 there is not relied on)
static bool g_photo_fourth = false;  // (the game thread)
extern "C" void site_02540060(Cpu* c) {
    g_photo_fourth = mods::dpad_items() && (c->r[0] & 0xFFFF) == 9;
    if (g_photo_fourth) c->r[0] = 8;
}
extern "C" void site_02540078(Cpu* c) {
    if (g_photo_fourth) c->r[31] = 3, g_photo_fourth = false;
}

// the Items grid's "on a button" check (see g_blue_roots): yes for our keys too, the cell noted for the blue
extern "C" void hook_02632754(Cpu* c) {
    const uint32_t cell = c->r[3];
    const uint8_t key = uint8_t(c->r[4]);
    f_02632754_orig(c);
    const bool xyr = c->r[3] & 0xFF;
    const bool ours = !xyr && mods::dpad_items() && mods::key_on_dpad(key);
    if (ours) c->r[3] = 1;
    mods::note_blue(mods::item_root(cell), ours);
}

// itemButton(this): button 3 reads R's held bit (0x10); for our item, the fourth button's (0x80)
extern "C" void hook_023E8C74(Cpu* c) {
    const uint32_t link = c->r[3];
    f_023E8C74_orig(c);
    if (mods::ours(link)) c->r[3] = ld8(link + mods::kItemButton) & mods::kFourthTrigger;
}
// hdMenuMain_c::getSelectedItemValue(this, receiver): the key X / Y / R would take
extern "C" void hook_0268F420(Cpu* c) {
    const uint32_t menu = c->r[3], focus = c->r[4];
    f_0268F420_orig(c);
    mods::g_last_menu.store(menu, std::memory_order_relaxed);
    if (mods::dpad_items()) mods::selected_value(c, menu, focus);
}
// dSv_info_c::initdata_to_card(this, card, dataNum): a Quest Log's initial data (erased, or a new file's empty one)
extern "C" void hook_025BAC50(Cpu* c) {
    const uint32_t log = c->r[5];
    f_025BAC50_orig(c);
    mods::dpad_items_quest_log_new(log);  // whether the mod is on or off: the choices belong to the old Quest Log
}

// one button per item: after the game's X / Y / R write, the same key off the d-pad (see after_xyr_assign). Round 7
// (the owner): the button the item came from is left empty, not given the other button's item: the game's own swap
// (assignItemSlot: the other of X / Y / R with the same key takes the slot's old key) undone to none, as
// refreshSelectedItem writes an empty button (the save's key and the play's item both FF), and the strip refreshed.
extern "C" void hook_02714B0C(Cpu* c) {
    const uint32_t slot = c->r[4];
    const uint8_t key = uint8_t(c->r[5]);
    const uint32_t info = mods::save_info();
    const uint8_t previous = info && slot < 3 ? ld8(info + mods::kSaveSelect + slot) : mods::dpad::kNone;
    int from = -1;
    if (info && slot < 3 && key != mods::dpad::kNone && mods::dpad_items())
        for (uint32_t b = 0; b < 3; b++)
            if (b != slot && ld8(info + mods::kSaveSelect + b) == key) from = int(b);
    f_02714B0C_orig(c);
    if (from >= 0 && ld8(info + mods::kSaveSelect + uint32_t(from)) != key) {
        st8(info + mods::kSaveSelect + uint32_t(from), mods::dpad::kNone);
        st8(mods::kGameInfo + mods::kPlaySelect + uint32_t(from), mods::dpad::kNone);
        mods::refresh_strip(c);
        LOG("[dpad-items] key %02X moved from %c to %c: %c left empty", key, "XYR"[from], "XYR"[slot], "XYR"[from]);
    }
    mods::after_xyr_assign(slot, key, previous);
}
// hdMenuButtons (the ITEMS / MAP tabs, ui+0x184): to StateID_MenuOpen (10496744), whose init plays the tabs' drop-in
// from its first frame. Round 8 (the owner: "Press A for Info on an item, then A to close: the menu replays its opening"):
// the window state (1049ECDC) leaves through ToMenu (1049EC84, its close 0270E844 at 0270E8E0), and ToMenu's execute
// calls this at 0270E42C on every entry. The tabs stay shown (StateID_Display) while a window is open, so on that way
// back the call is skipped; the menu's opening from play (previous state Play, 1049EC00) is the game's own. The UI's
// previous state is ui+0x1C (changeState 020063C0 keeps it at the machine's +0xC, 02006404). The game does it with the
// mod off too (ZeldaSW2 17 Dec, koff.png); skipped only with D-pad items on.
extern "C" void hook_0268DECC(Cpu* c) {
    if (mods::dpad_items()) {
        const uint32_t ui = ld32(GD(0x101F8344));
        if (ui && mods::guest(ui, 0x240) && c->r[3] == ld32(ui + 0x184)) {
            const uint32_t cur = ld32(ui + 0x18), d = cur ? ld32(cur + 8) : ld32(ui + 0x14);
            if (d == GD(0x1049EC84) && ld32(ui + 0x1C) == GD(0x1049ECDC)) {
                if (mods::dpad_items_log_on()) LOG("[dpad-items] the tabs' drop-in skipped (back from a window)");
                return;
            }
        }
    }
    f_0268DECC_orig(c);
}
// hdMenuItem_c::finishFloatSelection: a drag let go with no box of the game's under it (see touch_drop)
extern "C" void hook_0263198C(Cpu* c) {
    // the drag is over: its point no longer counts (the boxes also float during an assignment's flight)
    struct Forget { ~Forget() { mods::g_drag_x = mods::g_drag_y = 1e6f; } } forget;
    if (mods::touch_drop(c)) return;
    f_0263198C_orig(c);
}
// hdMenuItem_c::moveDragSelection(this, point): the finger's place (the event manager's mTouchCurrent, floatExecute
// 02631A78), for the box under it to glow and take the drop
extern "C" void hook_026315AC(Cpu* c) {
    const uint32_t point = c->r[4], cell = c->r[3];
    const bool ok = mods::dpad_items() && mods::guest(point, 8);
    const float fx = ok ? float(ldf32(point)) : 0, fy = ok ? float(ldf32(point + 4)) : 0;
    f_026315AC_orig(c);
    if (!ok) return;
    mods::g_drag_x = fx, mods::g_drag_y = fy;
    mods::g_drag_step = mods::step();
    mods::g_drag_cell.store(cell, std::memory_order_relaxed);
}
// cking::ui::input::EventMgr::findTarget(this) 02615ED0: the drop box for a drag (the nearest receiver that takes the
// dragged one). Round 7 (the owner): the box under the finger counts (see finger_target)
extern "C" void hook_02615ED0(Cpu* c) {
    const uint32_t mgr = c->r[3];
    f_02615ED0_orig(c);
    if (mods::dpad_items()) mods::finger_target(c, mgr);
}
// hdMenuItem_c::beginKeySelection(this, target): the game's own X / Y / R flight, drawn as ours (its icon hidden)
extern "C" void hook_02632BBC(Cpu* c) {
    const uint32_t cell = c->r[3], target = c->r[4];
    const bool record = !mods::g_own_flight && mods::dpad_items() && mods::g_stock_smooth.load(std::memory_order_relaxed) &&
                        mods::guest(cell, 0x100) && ld8(cell + 0xFC) && target && !(target & 3);  // (the target: on the stack)
    const float x0 = record ? float(ldf32(cell + 0xA4)) : 0, y0 = record ? float(ldf32(cell + 0xA8)) : 0;
    const float x1 = record ? float(ldf32(target)) : 0, y1 = record ? float(ldf32(target + 4)) : 0;
    f_02632BBC_orig(c);
    if (!record) return;
    const uint64_t now = mods::step();
    mods::g_stock_fly = {x0, y0, x1, y1, now, uint8_t(ld32(cell + 0xEC))};
    mods::g_hide_float_until.store(now + mods::kFlightSteps + mods::kHideMargin, std::memory_order_relaxed);
    if (mods::dpad_items_log_on()) LOG("[dpad-items] X / Y / R flight of item %02X drawn as the d-pad's", ld32(cell + 0xEC) & 0xFF);
}

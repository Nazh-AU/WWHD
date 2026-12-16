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
#include <atomic>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>

#include "context_buttons.h"
#include "dpad_art.h"
#include "game_layouts.h"
#include "fast_forward.h"
#include "game_settings_page.h"
#include "guest_addr.h"
#include "guest_hud.h"
#include "item_ring_icons.h"
#include "mods.h"
#include "packages.h"
#include "play_context.h"
#include "runtime.h"
#include "story_bag.h"
#include "story_notebook.h"
#include "../input.h"
#include "../menu_i18n.h"
#include "../overlay/hostui.h"
#include "../overlay/overlay.h"

extern "C" void f_023E8C74_orig(Cpu*);
extern "C" void f_0268F420_orig(Cpu*);
extern "C" void f_025BAC50_orig(Cpu*);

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
int menu_tab() {
    const uint32_t ui = ld32(kIngameUi);
    if (!guest(ui, kUiActiveTab + 4)) return -1;
    static const uint32_t in_menu = GD(0x1049ECB0);
    const uint32_t cur = ld32(ui + kUiCurrent);
    const uint32_t d = guest(cur, 12) ? ld32(cur + 8) : ld32(ui + kUiPending);
    if (d != in_menu) return -1;
    if (game_settings_page::page_open() || story_notebook::page_open() || story_bag::page_open() || overlay::blocks_input())
        return -1;
    return int(ld32(ui + kUiActiveTab));
}
bool items_page_open() { return menu_tab() == int(kTabItems); }

// ---- state ----
std::mutex g_mu;          // the pad reads and the frame boundary
Menu g_menu;              // the Items screen's L + direction
int g_armed = -1;         // a direction waiting for the game's answer to the X press
int g_armed_reads = 0;
bool g_answered = false;  // the game answered for this arming
struct Pending { int dir = -1; uint8_t key = kNone; uint32_t menu = 0; } g_pending;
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
bool g_drawn = false;

std::string settings_key(int log) { return "mod.dpad-items.log" + std::to_string(log + 1); }
void load_keys(int log) {
    g_keys = Keys{};
    std::string s;
    if (log >= 0 && hostui::get(settings_key(log).c_str(), s)) parse(s, g_keys);
    g_log = log;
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
Seen g_cross, g_rbox;
std::atomic<uint64_t> g_pass{1};

bool pane_seen(uint32_t pane, Seen& out) {
    constexpr uint32_t kParent = 0x0C, kSize = 0x3C, kFlags = 0x44, kAlpha = 0x45, kBase = 0x47, kGlobal = 0x48;
    if (!(ld8(pane + kFlags) & 1)) return false;
    float fade = 1.f;
    uint32_t p = ld32(pane + kParent);
    for (int depth = 0; p; depth++, p = ld32(p + kParent)) {
        if (depth == 32 || !guest(p, 0x90) || !(ld8(p + kFlags) & 1)) return false;
        if (ld8(p + kFlags) & 2) fade *= ld8(p + kAlpha) / 255.f;  // (it hands its alpha down)
    }
    const float w = (float)ldf32(pane + kSize), h = (float)ldf32(pane + kSize + 4);
    const int base = ld8(pane + kBase);
    if (!(w > 0 && h > 0 && w < 2000 && h < 2000) || base > 8) return false;
    const float x0 = -w * (base % 3) * .5f, y0 = h * (base / 3) * .5f;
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

// ---- drawing (the frame boundary) ----
// In play: the d-pad's three items around the game's own d-pad picture, the size of the Wind Waker's picture on up
// (P_Baton_00: 118 x 0.6 = 70.8 units of the cross's 58), each 44 of those units from the cross's centre (the
// Wind Waker sits 39 above it). On the Items screen: three boxes like the game's Y / X / R ones (the same picture
// and its proportions: 260 x 106, the label 78 wide 66 left of the box's centre, the icon 70 wide in the middle),
// at 0.72 of their size, right-aligned with R's box in the free band above the row, right of the MAP tab.
constexpr float kCrossUnits = 58, kIconUnits = 70.8f, kIconDist = 44;
constexpr float kBoxScale = 0.72f, kBoxW = 260, kBoxH = 106, kBoxPitch = 285, kBoxCap = 38, kBoxAlpha = 200,
                kLabelX = -66, kLabelW = 78, kItemW = 70, kBoxGap = 14;
constexpr int kBoxOrder[kDirs] = {0, 2, 1};  // left to right: d-pad left, down, right (as the buttons sit)

struct Out {
    std::vector<hud::Command> cmds;
    std::vector<hud::Handle> pics;
    void add(hud::Command c, hud::Handle pic = 0) {
        c.anchor = hud::Anchor::Center;  // layout-based places: the picture's centre stays the layout's
        cmds.push_back(std::move(c));
        pics.push_back(pic);
    }
    void picture(hud::Handle pic, float x, float y, float w, float h, uint32_t rgba, float u0 = 0, float u1 = 1) {
        if (!pic) return;
        hud::Command c;
        c.kind = hud::Command::Picture;
        c.x = x, c.y = y, c.w = w, c.h = h, c.rgba = rgba, c.u0 = u0, c.u1 = u1;
        add(c, pic);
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
    hud::Handle box = 0, label[kDirs] = {};
    uint64_t box_tried = 0;  // the pass of the last try to read the box (retried every 300 passes until read)
} g_art;
void art_handles() {
    auto& store = hud::store();
    const uint64_t gen = store.state_generation();
    if (g_art.generation != gen) g_art = Art{}, g_art.generation = gen;
    if (!g_art.box && (!g_art.box_tried || g_frames >= g_art.box_tried + 300)) {
        g_art.box_tried = g_frames ? g_frames : 1;
        game_layouts::Image img;
        std::string error;
        if (game_layouts::texture("IconSlideArea_00/DropSlideL_00^t", img, error))
            g_art.box = store.create_image(kOwner, img.width, img.height, img.width * 4, img.rgba.data(), img.rgba.size());
        else if (log_on()) LOG("[dpad-items] the game's box picture is not readable (%s): plain boxes", error.c_str());
    }
    static const int kArtDir[kDirs] = {dpad_art::kLeft, dpad_art::kRight, dpad_art::kDown};
    for (int d = 0; d < kDirs; d++)
        if (!g_art.label[d]) {
            constexpr int kSize = 96;
            const auto px = dpad_art::draw(kSize, dpad_art::Look::kLabel, kArtDir[d]);
            g_art.label[d] = store.create_image(kOwner, kSize, kSize, kSize * 4, px.data(), px.size());
        }
}

void hud_items(Cpu* c, Out& o, const Seen& cross, const uint8_t items[kDirs], const bool usable[kDirs]) {
    const float k = cross.w / kCrossUnits, icon = kIconUnits * k, dist = kIconDist * k;
    const float dx[kDirs] = {-dist, dist, 0}, dy[kDirs] = {0, 0, dist};
    for (int d = 0; d < kDirs; d++) {
        if (items[d] == kNone) continue;
        const hud::Handle pic = item_ring_icons::handle(c, items[d], kOwner);
        o.picture(pic, cross.x + dx[d] - icon / 2, cross.y + dy[d] - icon / 2, icon, icon,
                  with_alpha(0xFFFFFF00u, (usable[d] ? 1.f : 0.4f) * cross.fade));
    }
}

void menu_boxes(Cpu* c, Out& o, const Seen& rbox, const uint8_t items[kDirs]) {
    art_handles();
    const float k = rbox.h / kBoxH, s = kBoxScale * k;  // TV units per box unit: the live strip, then ours
    const float w = kBoxW * s, h = kBoxH * s, cap = kBoxCap * s, pitch = kBoxPitch * s;
    const float right = rbox.x + rbox.w / 2, cy = rbox.y - rbox.h / 2 - kBoxGap * k - h / 2;
    for (int i = 0; i < kDirs; i++) {
        const int d = kBoxOrder[i];
        const float cx = right - w / 2 - (kDirs - 1 - i) * pitch, x = cx - w / 2, y = cy - h / 2;
        const uint32_t box = with_alpha(0xFFFFFF00u, kBoxAlpha / 255.f * rbox.fade);
        if (g_art.box) {
            // the game's window: its left end, the left end's last columns stretched, the left end mirrored
            o.picture(g_art.box, x, y, cap, h, box);
            o.picture(g_art.box, x + cap, y, w - 2 * cap, h, box, 0.95f, 1.f);
            o.picture(g_art.box, x + w - cap, y, cap, h, box, 1.f, 0.f);
        } else {
            o.rect(x, y, w, h, with_alpha(0x80827C00u, kBoxAlpha / 255.f * rbox.fade));
        }
        const float lw = kLabelW * s;
        o.picture(g_art.label[d], cx + kLabelX * s - lw / 2, cy - lw / 2, lw, lw, with_alpha(0xFFFFFF00u, rbox.fade));
        if (items[d] == kNone) continue;
        const float iw = kItemW * s;
        o.picture(item_ring_icons::handle(c, items[d], kOwner), cx + s - iw / 2, cy - iw / 2, iw, iw,
                  with_alpha(0xFFFFFF00u, rbox.fade));
    }
}

void publish(Out& o) {
    auto& store = hud::store();
    const hud::Handle list = store.begin(kOwner, 0);  // the TV picture
    if (!list) return;
    for (size_t i = 0; i < o.cmds.size(); i++) {
        if (o.pics[i]) store.picture(kOwner, list, o.pics[i], o.cmds[i]);
        else store.append(kOwner, list, o.cmds[i]);
    }
    store.commit(kOwner, list);
    g_drawn = true;
}
void draw(Cpu* c, const playctx::PlayContext& ctx, uint32_t info, bool items_page) {
    uint8_t items[kDirs];
    bool any = false, usable[kDirs];
    for (int d = 0; d < kDirs; d++) {
        items[d] = item_now(info, g_keys.k[d]);
        any |= items[d] != kNone;
        usable[d] = ctxbtn::item_usable(ctx, items[d]) && !(g_blocked.load() & kDirBits[d]);
    }
    Seen cross, rbox;
    {
        std::lock_guard lk(g_seen_mu);
        cross = g_cross, rbox = g_rbox;
    }
    cross.fade *= cross.own;  // (the HUD fades the cross itself too)
    const bool show_play = any && on_foot(ctx) && !playctx::first_person(ctx) && fresh(cross) && cross.fade > 0;
    const bool show_menu = items_page && fresh(rbox);
    if (!show_play && !show_menu) {
        if (g_drawn) hud::store().drop(kOwner), g_drawn = false;
        return;
    }
    item_ring_icons::keep_only(items, kDirs, kOwner);
    Out o;
    if (show_menu) menu_boxes(c, o, rbox, items);
    else hud_items(c, o, cross, items, usable);
    publish(o);
}

// ---- the menu's answer to our X press (game thread, inside the game's call) ----
// The game asks from per-frame code too (its callers 02714FDC, 0268F4F8, 02693EC0 are in hot_functions.txt), so
// while armed every call answers none (nothing is lifted onto X whichever caller acts on the press) and the first
// answer is the one kept: the key under the cursor either way.
void selected_value(Cpu* c, uint32_t menu) {
    std::lock_guard lk(g_mu);
    if (g_armed < 0) return;
    if (!g_answered) {
        g_pending = {g_armed, uint8_t(c->r[3] & 0xFF), menu};
        g_answered = true;
    }
    c->r[3] = kNone;  // the game lifts nothing: X keeps its item
}

void apply_pending(Cpu* c) {
    const Pending p = g_pending;
    g_pending = Pending{};
    const uint32_t info = save_info();
    if (p.dir < 0 || !info || g_log < 0) return;
    uint8_t xyr[3];
    for (int b = 0; b < 3; b++) xyr[b] = ld8(info + kSaveSelect + b);
    const Swap w = assign(g_keys, p.dir, p.key, xyr);
    if (w.button >= 0) {
        // the game's own swap between buttons: the save's key and the play's item number
        st8(info + kSaveSelect + w.button, w.key_for_button);
        st8(kGameInfo + kPlaySelect + w.button, item_now(info, w.key_for_button));
        const uint32_t count = ld32(p.menu + kChildren), data = ld32(p.menu + kChildren + 4);
        const uint32_t strip = guest(p.menu, kChildren + 8) && data && kMenuStrip < count ? ld32(data + 4 * kMenuStrip) : 0;
        if (strip) {
            Cpu call = *c;
            guest_call(&call, kStripRefresh, {strip});
        }
    }
    store_keys();
    LOG("[dpad-items] Quest Log %d: %s gets key %02X (item %02X)%s; keys now %s", g_log + 1, dir_name(p.dir), p.key,
        item_now(info, p.key), w.button >= 0 ? " (swapped with X / Y / R)" : "", format(g_keys).c_str());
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
void dpad_items_after_input(Cpu*, uint32_t link) {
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
    draw(c, ctx, info, log >= 0 && items_page_open());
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
void dpad_items_pane(uint32_t pane) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    const char* n = (const char*)mem::ptr(pane + 0x80);
    Seen* s = nullptr;
    if (n[0] == 'C') {
        if (!std::strncmp(n, "CrossKeyBtn_00", 24)) s = &g_cross;
    } else if (n[0] == 'W' && n[2] == 'R') {
        if (!std::strncmp(n, "W_RDropSlide_00", 24)) s = &g_rbox;
    }
    if (!s) return;
    Seen v;
    if (!pane_seen(pane, v)) return;
    v.pass = g_pass.load(std::memory_order_relaxed);
    std::lock_guard lk(g_seen_mu);
    *s = v;
}

// the menu's A / B prompts go to the bottom right on the Items and MAP tabs (button_glyphs.cpp calculate_parts),
// out of the band where the d-pad's boxes are
bool dpad_items_prompts_down() {
    if (!g_on.load(std::memory_order_relaxed)) return false;
    const int tab = menu_tab();
    return tab == 0 || tab == 1;
}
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

// itemButton(this): button 3 reads R's held bit (0x10); for our item, the fourth button's (0x80)
extern "C" void hook_023E8C74(Cpu* c) {
    const uint32_t link = c->r[3];
    f_023E8C74_orig(c);
    if (mods::ours(link)) c->r[3] = ld8(link + mods::kItemButton) & mods::kFourthTrigger;
}
// hdMenuMain_c::getSelectedItemValue(this, receiver): the key X / Y / R would take
extern "C" void hook_0268F420(Cpu* c) {
    const uint32_t menu = c->r[3];
    f_0268F420_orig(c);
    if (mods::dpad_items()) mods::selected_value(c, menu);
}
// dSv_info_c::initdata_to_card(this, card, dataNum): a Quest Log's initial data (erased, or a new file's empty one)
extern "C" void hook_025BAC50(Cpu* c) {
    const uint32_t log = c->r[5];
    f_025BAC50_orig(c);
    mods::dpad_items_quest_log_new(log);  // whether the mod is on or off: the choices belong to the old Quest Log
}

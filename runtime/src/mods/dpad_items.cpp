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
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>

#include "context_buttons.h"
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
// the Items screen has the controller: the menu's state is "in the menu" on its Items tab, and none of the port's
// pages over it (the settings page, the story notebook, the bag's extra pages) is open
bool items_page_open() {
    const uint32_t ui = ld32(kIngameUi);
    if (!guest(ui, kUiActiveTab + 4)) return false;
    static const uint32_t in_menu = GD(0x1049ECB0);
    const uint32_t cur = ld32(ui + kUiCurrent);
    const uint32_t d = guest(cur, 12) ? ld32(cur + 8) : ld32(ui + kUiPending);
    if (d != in_menu || ld32(ui + kUiActiveTab) != kTabItems) return false;
    return !game_settings_page::page_open() && !story_notebook::page_open() && !story_bag::page_open() &&
           !overlay::blocks_input();
}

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

// ---- drawing (the frame boundary) ----
// TV units (1280 x 720) anchored to the top right: the d-pad's cross below the game's X / Y / R. Up is the
// game's (the Wind Waker): a dim stub only.
constexpr float kCx = 1280 - 112, kCy = 250, kArm = 38, kIcon = 40;
struct Out {
    std::vector<hud::Command> cmds;
    std::vector<hud::Handle> pics;
    void add(hud::Command c, hud::Handle pic = 0) {
        c.anchor = hud::Anchor::TopRight;
        cmds.push_back(std::move(c));
        pics.push_back(pic);
    }
    void circle(float x, float y, float r, uint32_t rgba, bool outline = false, float thick = 2) {
        hud::Command c;
        c.kind = outline ? hud::Command::CircleOutline : hud::Command::Circle;
        c.x = x, c.y = y, c.size = r, c.rgba = rgba, c.thickness = thick;
        add(c);
    }
    void rect(float x, float y, float w, float h, uint32_t rgba) {
        hud::Command c;
        c.kind = hud::Command::Rect;
        c.x = x, c.y = y, c.w = w, c.h = h, c.rgba = rgba;
        add(c);
    }
    void text(const char* s, float x, float y, float size, uint32_t rgba) {
        hud::Command c;
        c.kind = hud::Command::Text;
        c.x = x, c.y = y, c.size = size, c.rgba = rgba, c.text = s;
        add(c);
    }
};
void cross(Cpu* c, Out& o, float cx, float cy, const uint8_t items[kDirs], const bool usable[kDirs]) {
    const float dx[kDirs] = {-kArm, kArm, 0}, dy[kDirs] = {0, 0, kArm};
    o.rect(cx - kArm, cy - 9, 2 * kArm, 18, 0x00000070);  // the cross
    o.rect(cx - 9, cy - kArm, 18, 2 * kArm, 0x00000070);
    o.circle(cx, cy - kArm, 7, 0xFFFFFF30);                // up: the game's
    for (int d = 0; d < kDirs; d++) {
        const float x = cx + dx[d], y = cy + dy[d];
        o.circle(x, y, kIcon * 0.55f, 0x101018B0);
        o.circle(x, y, kIcon * 0.55f, 0xFFFFFF50, true, 2);
        if (items[d] == kNone) continue;
        const hud::Handle pic = item_ring_icons::handle(c, items[d], kOwner);
        if (!pic) continue;
        hud::Command p;
        p.kind = hud::Command::Picture;
        p.x = x - kIcon * 0.45f, p.y = y - kIcon * 0.45f, p.w = p.h = kIcon * 0.9f;
        p.rgba = usable[d] ? 0xFFFFFFFF : 0xFFFFFF60;
        o.add(p, pic);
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
    const bool show_play = any && on_foot(ctx) && !playctx::first_person(ctx);
    if (!show_play && !items_page) {
        if (g_drawn) hud::store().drop(kOwner), g_drawn = false;
        return;
    }
    item_ring_icons::keep_only(items, kDirs, kOwner);
    Out o;
    if (items_page) {
        // the Items screen: the d-pad's items and how to set them, at the bottom right
        const float x = 1280 - 150, y = 600;
        o.rect(x - 110, y - 75, 220, 150, 0x000000A0);
        o.text(menu_i18n::tr("D-pad"), x - 100, y - 70, 20, 0xFFFFFFFF);
        for (int d = 0; d < kDirs; d++) usable[d] = true;
        cross(c, o, x, y - 10, items, usable);
        o.text(menu_i18n::tr("L + left / right / down"), x - 100, y + 50, 16, 0xFFE680FF);
    } else {
        cross(c, o, kCx, kCy, items, usable);
    }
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

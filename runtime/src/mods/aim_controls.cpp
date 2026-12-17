// (this fork, 2026-12-18) Use items with R: while Link has an item out, R uses it, ZR keeps the game's own second job,
// and B puts the item away. On by default. The owner's rules (18 Dec, replacing "Aim with ZR"): "R is the use button for
// the item in your hand"; ZR is the second function (the bow's arrows, setting a bomb down, the shield); B puts every
// item away in one press, the Skull Hammer and the Deku Leaf too; with an item out R is that item's, not the item on
// R's own place (B first, then R); L has no new job. The rules without the game: aim_rules.h. The game's own code does
// every action:
//
// - R: Link's bit 0x10 (setStickData 023F32E4) is moved to the button the item is on (X 0x04, Y 0x08, the fourth 0x80),
//   pressed, held and let go, so R does what that button does: the bow draws while it is held and shoots on letting go
//   (023EB208), the hookshot fires on letting go and a press calls it back (023EAD5C), the grappling hook throws on
//   letting go (023EC084) and lets go of the rope, the boomerang throws on the pad's release word (023EB510; site
//   023EB548 gets the button's release bit), the Skull Hammer, the Deku Leaf and an empty bottle swing (itemTrigger
//   023EAB40), the hammer in a jump (checkJumpCutFromButton 0241A154), the leaf opens in the air (checkFanGlideProc
//   0241A578). An item on R itself: nothing to do.
// - A held bomb (the bag's, or a bomb flower's): R throws it (procGrabThrow_init 023E9E48, what the bomb button does
//   in checkNextActionGrab 023EA1AC). Pots, barrels and the rest: the game's own.
// - The boat's cannon and salvage arm and the Picto Box's shutter read A off the pad themselves (d_a_ship.cpp:2881,
//   2970), so there R is A at the pad, while A's word is that action.
// - B, aiming: the put-away the aim states call each step (cancelItemUpperReadyAnime 023EACD4: the do status RETURN and
//   A's trigger) runs as for A, and since that only lowers the item, the game's put-away (setAnimeUnequip 023ECEF0,
//   A's "Put Away") right after it. B with the item in hand: A's "Put Away" (checkItemChangeFromButton 023EFB68: do
//   status 8 and A's trigger) in place of drawing the sword. The telescope and the Picto Box: the game's own B ends the
//   view, then the put-away. Leaf flight: B closes the leaf as A "Cancel" does (the game's B draws the sword as well);
//   the leaf stays in hand, so R opens it again. B in mid-air, on the rope and with a bomb: the game's own. B puts away
//   only where the game's B had the sword or nothing to offer (g_b_away), so a "Back" or "Let Go" of the game's stays.
// - The HUD: B says "Back" (aiming), "Put Away" (in hand), "Cancel" (leaf flight), and A's same word goes (A still does
//   it). R's word (Fire, Throw, Swing, Salvage) is the game's own, from the player's CommandGuide_00.msbt; the HUD has
//   no text on R (CommandGuide_00.bflyt: A, B, X and ZR only), so it is drawn here. With another button's item out, R's
//   item picture (L_RItemIcon_00) is not drawn until the item is put away. The bow's arrow box and ZR's "Switch Arrow"
//   are the game's own.
//
// Left as the game has them: the sword, enemies' weapons, the Wind Waker, what is used at once or worn (full bottles,
// bait, pears, letters, Iron Boots, Magic Armor), the boomerang in flight (the hand is empty), the bow mini-game.

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "guest_addr.h"
#include "../input.h"
#include "aim_rules.h"
#include "game_layouts.h"
#include "game_look.h"
#include "guest_hud.h"
#include "mods.h"
#include "msbt_text.h"
#include "play_context.h"
#include "runtime.h"
#include "story_notebook.h"
#include "story_notebook_game.h"
#include "story_notebook_page.h"  // fit_to_screen

extern "C" void f_023EACD4_orig(Cpu*);
extern "C" void f_023EFB68_orig(Cpu*);
extern "C" void f_023EA1AC_orig(Cpu*);

namespace mods {
namespace {
using namespace aimrules;
namespace hud = guestmods::hud;
constexpr const char* kOwner = "use-items-r";

const uint32_t kGameInfo = GD(0x1046F0B0);
constexpr uint32_t kPlayer = 0x5B2C, kLinkSize = 0x8284;
constexpr uint32_t kEventMode = 0x5292, kDoStatus = 0x5BB7, kBStatus = 0x5BB6, kPlaySelect = 0x5BBB, kButtonMode = 0x5BCC;
constexpr uint32_t kPlayerStatus0 = 0x5CD8, kShipRide = 0x10000;
constexpr uint8_t kActReturn = 0x07, kActPutAway = 0x08, kActCancel = 0x27, kActSword = 0x35, kActFire = 0x3F,
                  kActSalvage = 0x40, kActPhoto = 0x20;
// Link (daPy_lk_c); mDemo is +0x420, its mode +0x10 (0x44: the bow mini-game)
constexpr uint32_t kDemoMode = 0x430, kUpperAnime = 0x5888, kGrabActor = 0x65A4, kCurProc = 0x65F0, kReadyItemBtn = 0x68D9,
                   kItemTrigger = 0x690D, kItemButton = 0x690E, kEquipItem = 0x69B0, kModeFlg = 0x6A70;
constexpr uint32_t kModeMidair = 0x2, kModeItemChange = 0x4;  // (023EFB68 acts with 0x4 only)

std::atomic<bool> g_on{true};
// ---- Link's steps (the game thread) ----
bool g_prev_r = false;         // R held at the last step, counted for the item's button
bool g_released = false;       // R let go this step: the boomerang's release
uint32_t g_b_back = 0;         // Link, when B asked this step for the put-away
uint32_t g_throw = 0;          // Link, when R asked this step to throw the held bomb
bool g_b_away = false;         // the last step ended with B free for the put-away (its word is "Put Away")
int g_scope_steps = 0;         // B pressed in the telescope's or the Picto Box's view: steps left to put it away after
// ---- for the HUD and the pad ----
std::atomic<uint8_t> g_word{0};       // Word on R now
std::atomic<bool> g_hide_r{false};    // another button's item is out: R's item picture is not drawn
std::atomic<bool> g_pad_state{false}; // the cannon, the salvage arm or the Picto Box's view: R may count as A

bool is_link(uint32_t link) {
    return link && (link & 3) == 0 && link >= mem::kMem2Start && link + kLinkSize <= mem::kMem2End &&
           ld32(kGameInfo + kPlayer) == link;
}
bool guest(uint32_t p, uint32_t size) { return (p & 3) == 0 && p >= mem::kMem2Start && p <= mem::kMem2End - size; }
uint8_t select_item(uint32_t slot) { return ld8(kGameInfo + kPlaySelect + slot); }
bool on_boat() { return ld32(kGameInfo + kPlayerStatus0) & kShipRide; }
// Link holds a bomb over his head (fpcNm_BOMB_e 0x126, the one checkNextActionGrab asks for; Bomb2 0x127)
bool bomb_held(uint32_t link) {
    const uint32_t a = ld32(link + kGrabActor);
    if (!guest(a, 0x10)) return false;
    const uint16_t name = ld16(a + 8);
    return name == 0x126 || name == 0x127;
}
bool playing(uint32_t link) {
    return g_on.load(std::memory_order_relaxed) && is_link(link) && ld8(kGameInfo + kEventMode) == 0 && ld32(link + kDemoMode) != 0x44;
}
// The item out now (0: none), as R sees it
uint16_t item_out(uint32_t link) {
    const uint32_t proc = ld32(link + kCurProc);
    if (proc == kProcGlide) return kDekuLeaf;  // (in flight the hand's number is 0x102)
    if (bomb_held(link)) return kBombs;
    const uint16_t item = ld16(link + kEquipItem);
    if (!usable(item)) return 0;
    if (on_boat() && !aim_on_boat(proc)) return 0;  // (the cannon and the salvage arm: at the pad)
    return item;
}
uint8_t item_slot(uint32_t link, uint16_t item) {
    uint8_t select[5];
    for (uint32_t s = 0; s < 5; s++) select[s] = select_item(s);
    return slot_of(item, ld8(link + kReadyItemBtn), select);
}
bool log_on() { return dpad_items_log_on(); }
}  // namespace

bool aim_controls() { return g_on.load(std::memory_order_relaxed); }
void set_aim_controls(bool on) {
    g_on.store(on, std::memory_order_relaxed);
    LOG("[use-r] Use items with R: %s", on ? "on" : "off");
}

// The pad read (pad_play_rules): R as A where the game reads A off the pad itself
void aim_controls_pad(input::PadState& p) {
    static PadR r;
    bool mode = false;
    if (g_on.load(std::memory_order_relaxed) && g_pad_state.load(std::memory_order_relaxed)) {
        const uint8_t a = play_context().a_action;
        mode = r.as_a || a == kActFire || a == kActSalvage || a == kActPhoto;  // (once held, until the state ends)
    }
    const int what = r.step(mode, (p.buttons & input::kR) != 0);
    if (what & 1) p.buttons &= ~uint32_t(input::kR);
    if (what & 2) p.buttons |= input::kA;
}

// Before setStickData: with another button's item out, R is let through when that button is (else the game drops the
// press and buzzes, as for an item that can't be used now). Returns the mode to put back, -1: nothing changed.
int aim_controls_before_input(uint32_t link) {
    if (!playing(link)) return -1;
    const uint16_t item = item_out(link);
    if (!item) return -1;
    const uint8_t mode = ld8(kGameInfo + kButtonMode);
    if ((mode & 0x20) || !(item == kBombs || (mode & mode_bit(item_slot(link, item))))) return -1;
    st8(kGameInfo + kButtonMode, mode | 0x20);
    return mode;
}
void aim_controls_restore_input(int mode) {
    if (mode >= 0) st8(kGameInfo + kButtonMode, uint8_t(mode));
}

void aim_controls_after_input(Cpu*, uint32_t link) {
    g_b_back = g_throw = 0;
    g_released = false;
    const bool was = g_prev_r;
    g_prev_r = false;
    if (!playing(link)) {
        g_scope_steps = 0;
        return;
    }
    const uint32_t proc = ld32(link + kCurProc), mode = ld32(link + kModeFlg);
    uint8_t trig = ld8(link + kItemTrigger), button = ld8(link + kItemButton);
    const uint16_t item = item_out(link);
    if (g_scope_steps > 0) g_scope_steps--;
    if (!item) return;
    const bool boat = on_boat();

    // R
    if (item == kBombs) {
        if (trig & kR) g_throw = link;
        trig &= ~kR, button &= ~kR;
    } else if (proc == kProcScope && scope(item)) {
        trig &= ~kR, button &= ~kR;  // the telescope: nothing; the Picto Box: A, at the pad
    } else {
        const uint8_t slot = boat ? ld8(link + kReadyItemBtn) : item_slot(link, item);
        if (slot != 2) {
            if (log_on() && (trig & kR))
                LOG("[use-r] R uses item %02X (button %u), proc %02X, trigger %02X", item, slot, proc, trig);
            g_prev_r = (button & kR) != 0;
            g_released = was && !g_prev_r;
            trig = moved(trig, slot_bit(slot)), button = moved(button, slot_bit(slot));
            if (!boat && ld8(link + kReadyItemBtn) != slot) st8(link + kReadyItemBtn, slot);
        }
    }

    // B
    if (proc == kProcGlide) {
        if (trig & kB) {
            trig = uint8_t((trig & ~kB) | kA);
            if (log_on()) LOG("[use-r] B closes the leaf");
        }
        button &= ~kB;
    } else if (proc == kProcScope && scope(item)) {
        if (trig & kB) g_scope_steps = 30;  // the game's own B ends the view (or the album first)
    } else if (!boat && item != kBombs && !(mode & kModeMidair) && !on_rope(proc)) {
        const bool after_scope = g_scope_steps > 0 && scope(item) && (mode & kModeItemChange);
        if (aim_on_foot(proc) || g_b_away || after_scope) {
            if ((trig & kB) || after_scope) g_b_back = link;
            trig &= ~kB, button &= ~kB;
        }
    }
    st8(link + kItemTrigger, trig);
    st8(link + kItemButton, button);
}

// the end of Link's step (camera.cpp's hook on his execute): the words on the buttons, and what R's place shows
void aim_controls_hud(uint32_t link) {
    g_b_away = false;
    uint16_t item = 0;
    Word w = Word::none;
    bool pad = false;
    if (playing(link)) {
        const uint32_t proc = ld32(link + kCurProc), mode = ld32(link + kModeFlg);
        const bool boat = on_boat(), midair = (mode & kModeMidair) != 0;
        const uint8_t a = ld8(kGameInfo + kDoStatus), b = ld8(kGameInfo + kBStatus);
        auto shown = [&](uint8_t act) {  // B says it; A's same word goes
            st8(kGameInfo + kBStatus, act);
            if (a == act) st8(kGameInfo + kDoStatus, 0);
        };
        item = item_out(link);
        w = word(item);
        if (boat && proc == kProcCannon) item = kBombs, w = Word::fire, pad = true;
        else if (boat && proc == kProcCrane) item = kGrapplingHook, w = Word::salvage, pad = true;
        else if (proc == kProcGlide) w = Word::none, shown(kActCancel);
        else if (item == kBombs) {}
        else if (scope(item) && (proc == kProcScope || proc == 0x8A)) pad = item != kTelescope;
        else if (item && (aim_on_foot(proc) || aim_on_boat(proc))) {
            if (!midair) shown(kActReturn);
        } else if (item) {
            if (on_rope(proc) || (midair && item != kSkullHammer)) w = Word::none;
            // the game's own B here is the sword or nothing: B is free for the put-away
            if (!midair && !on_rope(proc) && (mode & kModeItemChange) && (b == 0 || b == kActSword)) {
                g_b_away = true;
                shown(kActPutAway);
            }
        }
    }
    if (item && log_on()) {
        static uint32_t last = ~0u;
        const uint32_t now = ld32(link + kCurProc) << 16 | item << 4 | uint32_t(w);
        if (now != last) last = now, LOG("[use-r] item %02X out, proc %02X, mode %08X: R word %u, A %02X, B %02X", item,
                                         ld32(link + kCurProc), ld32(link + kModeFlg), unsigned(w), ld8(kGameInfo + kDoStatus), ld8(kGameInfo + kBStatus));
    }
    g_word.store(uint8_t(w), std::memory_order_relaxed);
    g_hide_r.store(item && select_item(2) != item, std::memory_order_relaxed);
    g_pad_state.store(pad, std::memory_order_relaxed);
}

void aim_controls_boomerang_release(Cpu* c) {
    if (!g_released || !g_on.load(std::memory_order_relaxed) || !is_link(c->r[31])) return;
    c->r[8] |= release_bit(ld8(c->r[31] + kReadyItemBtn));
    if (log_on()) LOG("[use-r] R let go: the boomerang's release");
}

// ---- R's word on the HUD (the frame boundary) ----
namespace {
struct Plate {
    float x = 0, y = 0, fade = 0;  // R's plate: its centre (TV units, 1280 x 720) and how much it shows
    uint64_t pass = 0;
};
std::mutex g_plate_mu;
Plate g_plate;
std::atomic<uint64_t> g_pass{1};
bool g_drawn = false;
game_look::Look g_look(kOwner, "use-items-r");

std::atomic<int> g_words_state{0};  // 0 not read, 1 reading, 2 read, 3 failed
std::string g_words[5];             // by Word (written before the state turns 2)
const std::string& shown_word(Word w) {
    int expected = 0;
    if (g_words_state.compare_exchange_strong(expected, 1))
        std::thread([] {
            // (the game may still be opening its 2D pack: tried again every second for up to 5 minutes)
            std::string error;
            for (int tries = 0; tries < 300; tries++) {
                if (tries) std::this_thread::sleep_for(std::chrono::seconds(1));
                game_layouts::Bytes msbt;
                error.clear();
                if (!game_layouts::file("CommandGuide_00_msbt", "CommandGuide_00.msbt", msbt, error)) continue;
                const auto texts = msbt::texts(msbt);
                constexpr const char* kLabels[5] = {nullptr, "T_ACT_Command_43", "T_ACT_Command_15", "T_ACT_Command_41", "T_ACT_Command_44"};
                for (int i = 1; i < 5; i++)
                    if (const auto it = texts.find(kLabels[i]); it != texts.end()) g_words[i] = it->second;
                LOG("[use-r] R's words: \"%s\", \"%s\", \"%s\", \"%s\" (CommandGuide_00.msbt), after %d tries", g_words[1].c_str(),
                    g_words[2].c_str(), g_words[3].c_str(), g_words[4].c_str(), tries + 1);
                g_words_state.store(2);
                return;
            }
            LOG("[use-r] R's words could not be read (%s)", error.c_str());
            g_words_state.store(3);
        }).detach();
    static const std::string none;
    return g_words_state.load() == 2 ? g_words[size_t(w)] : none;
}
bool named(uint32_t pane, const char* name) { return !std::strncmp((const char*)mem::ptr(pane + 0x80), name, 24); }
}  // namespace

// Pane::Draw (aspect.cpp), every pane: true, the pane is not drawn (R's item picture while another item is out)
bool aim_controls_pane(uint32_t pane, bool (*on_tv)(uint32_t root)) {
    if (!g_on.load(std::memory_order_relaxed)) return false;
    const char* n = (const char*)mem::ptr(pane + 0x80);
    if ((n[0] != 'L' && n[0] != 'P') || n[1] != '_' || n[2] != 'R') return false;
    constexpr uint32_t kParent = 0x0C, kFlags = 0x44, kAlpha = 0x45, kGlobal = 0x48;
    const uint32_t parent = ld32(pane + kParent);
    if (!guest(parent, 0xA0)) return false;
    // (the Items screen's strip has a P_R_00 too, in another parent)
    if (n[0] == 'L') return g_hide_r.load(std::memory_order_relaxed) && named(pane, "L_RItemIcon_00") && named(parent, "P_R_00") &&
                            guest(ld32(parent + kParent), 0xA0) && named(ld32(parent + kParent), "N_R_00");
    if (!named(pane, "P_R_00") || !named(parent, "N_R_00")) return false;
    uint32_t root = pane;
    float fade = ld8(pane + kAlpha) / 255.f;
    for (int i = 0; i < 32 && guest(ld32(root + kParent), 0x90); i++) {
        root = ld32(root + kParent);
        if (!(ld8(root + kFlags) & 1)) return false;
        if (ld8(root + kFlags) & 2) fade *= ld8(root + kAlpha) / 255.f;
    }
    if (!on_tv(root)) return false;
    const float gx = (float)ldf32(pane + kGlobal + 0xC), gy = (float)ldf32(pane + kGlobal + 0x1C);
    if (!std::isfinite(gx) || !std::isfinite(gy)) return false;
    std::lock_guard lk(g_plate_mu);
    g_plate = {640 + gx, 360 - gy, fade, g_pass.load(std::memory_order_relaxed)};
    return false;
}

void aim_controls_service(Cpu* c) {
    const uint64_t pass = g_pass.fetch_add(1, std::memory_order_relaxed) + 1;
    auto none = [] {
        if (g_drawn) hud::store().drop(kOwner), g_drawn = false;
    };
    static const bool wanted = (play_context_want(true), true);
    (void)wanted;
    const playctx::PlayContext ctx = play_context();
    if (!g_on.load(std::memory_order_relaxed) || !ctx.has(playctx::kInGame) || !ctx.has(playctx::kLink)) {
        g_word.store(0), g_hide_r.store(false), g_pad_state.store(false);
        return none();
    }
    const Word w = Word(g_word.load(std::memory_order_relaxed));
    Plate plate;
    {
        std::lock_guard lk(g_plate_mu);
        plate = g_plate;
    }
    if (w == Word::none || !ctx.has(playctx::kInPlay) || plate.pass + 3 < pass || plate.fade <= 0) return none();
    const std::string& word = shown_word(w);
    if (word.empty()) return none();
    // As the HUD writes ZR's word on its plate (measured on ZeldaSW2 17 Dec: right-aligned at x 1230, the plate's centre
    // at 1202; the letters' centre about 10 under the plate's; the size 25.7, calculated from "Switch Arrow" 145 wide,
    // bow_stock.png). With R's own item its picture and count are on the plate: the word goes under them, at the right
    constexpr float kSize = 25.7f, kRight = 28, kDown = 10, kOwnRight = 50, kOwnDown = 46;
    const bool own = !g_hide_r.load(std::memory_order_relaxed);
    namespace font = story_notebook::font;
    const std::string text = font::kBold + font::kBlueEdge + word;
    g_look.ui = &story_notebook::game_ui();
    g_look.load_glyphs(c, {text});
    const float width = g_look.measure(font::plain_text(text), kSize);
    if (width <= 0) return;  // (the glyphs aren't there yet: the next pass)
    hud::Command t;
    t.kind = hud::Command::Text;
    t.anchor = hud::Anchor::Center;
    t.text = text, t.size = kSize;
    t.x = plate.x + (own ? kOwnRight : kRight) - width, t.y = plate.y + (own ? kOwnDown : kDown) - kSize / 2;
    t.rgba = 0xFFFFFF00u | uint32_t(std::min(1.f, plate.fade) * 255.f + 0.5f);
    auto& store = hud::store();
    std::vector<hud::Handle> images;
    std::vector<hud::Command> texts = g_look.render({t}, images, 0);
    story_notebook::fit_to_screen(texts, 0);
    const hud::Handle list = store.begin(kOwner, 0);
    if (!list) return;
    g_look.append(list, texts, images);
    if (!store.commit(kOwner, list)) {
        static bool said = false;
        if (!said) said = true, LOG("[use-r] the HUD store dropped R's word: %s", store.error(kOwner).c_str());
    }
    g_drawn = true;
    if (log_on()) {
        static int last = -1;
        const int now = int(w) * 2 + own;
        if (now != last) last = now, LOG("[use-r] R says \"%s\" (%.0f wide) at plate (%.0f, %.0f), %s", word.c_str(), width, plate.x, plate.y,
                                         own ? "under its own item" : "its item hidden");
    }
}

void aim_controls_reset() {  // a state load
    g_prev_r = g_released = g_b_away = false;
    g_b_back = g_throw = 0;
    g_scope_steps = 0;
    g_word.store(0), g_hide_r.store(false), g_pad_state.store(false);
}

// ---- the hooks' side ----
// daPy_lk_c::cancelItemUpperReadyAnime (023EACD4), called by the aim states each step; B asked for the put-away: made as
// for A (its sound, the arm, procWait_init), then the item put away (setAnimeUnequip)
bool aim_b_back(Cpu* c, uint32_t link) {
    if (!link || link != g_b_back) return false;
    g_b_back = 0;
    const uint8_t was_do = ld8(kGameInfo + kDoStatus), was_trig = ld8(link + kItemTrigger);
    st8(kGameInfo + kDoStatus, kActReturn);
    st8(link + kItemTrigger, was_trig | kA);
    f_023EACD4_orig(c);
    st8(kGameInfo + kDoStatus, was_do);
    st8(link + kItemTrigger, uint8_t((ld8(link + kItemTrigger) & ~kA) | (was_trig & kA)));
    const uint32_t done = c->r[3];
    if (done) {
        Cpu call = *c;
        guest_call(&call, GC(0x023ECEF0), {link});
    }
    if (log_on()) LOG("[use-r] B while aiming: %s", done ? "put away" : "the game's put-away did not act");
    return true;
}
// daPy_lk_c::checkItemChangeFromButton (023EFB68): B with the item in hand: A's "Put Away" alone for this call
bool aim_b_put_away(Cpu* c, uint32_t link) {
    if (!link || link != g_b_back) return false;
    const uint8_t was_do = ld8(kGameInfo + kDoStatus), was_trig = ld8(link + kItemTrigger);
    const uint16_t upper = ld16(link + kUpperAnime);
    st8(kGameInfo + kDoStatus, kActPutAway);
    st8(link + kItemTrigger, kA);
    f_023EFB68_orig(c);
    st8(kGameInfo + kDoStatus, was_do);
    st8(link + kItemTrigger, was_trig);
    if (ld16(link + kUpperAnime) != upper) {
        g_b_back = 0, g_scope_steps = 0;
        if (log_on()) LOG("[use-r] B: item %02X put away", ld16(link + kEquipItem));
    }
    return true;
}
// daPy_lk_c::checkNextActionGrab (023EA1AC): R throws the held bomb, unless the game did something else first
void aim_bomb_throw(Cpu* c, uint32_t link) {
    f_023EA1AC_orig(c);
    if (!link || link != g_throw) return;
    g_throw = 0;
    if (c->r[3] || !bomb_held(link)) return;
    Cpu call = *c;
    c->r[3] = guest_call(&call, GC(0x023E9E48), {link, 0});  // procGrabThrow_init(0)
    if (log_on()) LOG("[use-r] R throws the bomb: %u", c->r[3]);
}

}  // namespace mods

extern "C" void hook_023EACD4(Cpu* c) {
    if (!mods::aim_b_back(c, c->r[3])) f_023EACD4_orig(c);
}
extern "C" void hook_023EFB68(Cpu* c) {
    if (!mods::aim_b_put_away(c, c->r[3])) f_023EFB68_orig(c);
}
extern "C" void hook_023EA1AC(Cpu* c) { mods::aim_bomb_throw(c, c->r[3]); }

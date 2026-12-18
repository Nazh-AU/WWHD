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
//   are the game's own. A hidden word stays hidden through the step its state ends in and the HUD's one-step lag (round
//   3). With the item in hand while Link is busy with it (defending with ZR, a swing) B says nothing and A's "Put Away" is
//   hidden: B can't draw the sword there.
//
// Left as the game has them: the sword, enemies' weapons, the Wind Waker, what is used at once or worn (full bottles,
// bait, pears, letters, Iron Boots, Magic Armor), the boomerang in flight (the hand is empty), the bow mini-game.

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "guest_addr.h"
#include "../button_glyphs.h"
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
extern "C" void f_02599584_orig(Cpu*);
extern "C" void f_02592144_orig(Cpu*);

namespace mods {
namespace {
using namespace aimrules;
namespace hud = guestmods::hud;
constexpr const char* kOwner = "use-items-r";

const uint32_t kGameInfo = GD(0x1046F0B0);
constexpr uint32_t kPlayer = 0x5B2C, kLinkSize = 0x8284;
constexpr uint32_t kEventMode = 0x5292, kZrStatus = 0x5BB5, kDoStatus = 0x5BB7, kBStatus = 0x5BB6, kPlaySelect = 0x5BBB,
                   kButtonMode = 0x5BCC;
const uint32_t kSave = GD(0x101F84DC);  // dComIfGs_ea(): the save; its magic at +0x34 (status A +0x20, mMagic +0x14)
constexpr uint32_t kPlayerStatus0 = 0x5CD8, kShipRide = 0x10000;
constexpr uint8_t kActReturn = 0x07, kActPutAway = 0x08, kActCancel = 0x27, kActSword = 0x35, kActFire = 0x3F,
                  kActSalvage = 0x40, kActPhoto = 0x20, kActSwitchArrow = 0x22;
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
constexpr int kAwaySteps = 30;  // (the unequip takes 4 steps, measured 18 Dec; the count ends at the empty hand anyway)
int g_away = 0;                // B has put the item away: steps left for its words to settle at once (no "Back" flash)
bool g_zr_seen = false;        // the bow's "Switch Arrow" shown in this aim (the game blanks it while an arrow is drawn)
bool g_zr_ours = false;        // the "Switch Arrow" shown is ours (the game had none): ZR now gets the "can't" sound
// ---- for the HUD and the pad ----
std::atomic<uint8_t> g_word{0};       // Word on R now
std::atomic<bool> g_hide_r{false};    // another button's item is out: R's item picture is not drawn
std::atomic<bool> g_pad_state{false}; // the cannon, the salvage arm or the Picto Box's view: R may count as A
std::atomic<uint8_t> g_a_game{0};     // A's action as the game set it
std::atomic<bool> g_hide_a{false};    // A's word is said by another button (R's word, or B's): not drawn
uint8_t g_hidden_act = 0;             // the action hidden on A (its status may outlast the state by a step)
int g_hidden_left = 0;                // steps the hiding lasts once A's status is no longer that action
int g_hidden_since = 0;               // steps since the state that hides it
// the HUD draws A's word a step after its status (the log of round 3: "Throw" drawn the step its status was already 0),
// so 1 step would do; 3 for a margin. A's status still the hidden action: hidden for at most 15 steps (0.5 s) past the state
constexpr int kHideLag = 3, kHideCap = 15;
std::atomic<bool> g_round3{true};     // (debug server "aimlog fix 0|1") round 3's fixes, for a comparison
std::atomic<bool> g_log_live{false};  // (debug server "aimlog 0|1") the log lines without the [dev] variable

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
bool log_on() { return dpad_items_log_on() || g_log_live.load(std::memory_order_relaxed); }
uint8_t magic() {
    const uint32_t save = ld32(kSave);
    return save >= 0x10000000 && save < mem::kMem2End - 0x40 ? ld8(save + 0x34) : 0;
}
}  // namespace

bool aim_controls() { return g_on.load(std::memory_order_relaxed); }
bool aim_controls_r_word() { return g_word.load(std::memory_order_relaxed) != 0; }
void set_aim_controls(bool on) {
    g_on.store(on, std::memory_order_relaxed);
    LOG("[use-r] Use items with R: %s", on ? "on" : "off");
}
void set_aim_controls_debug(int log, int fix) {
    if (log >= 0) g_log_live.store(log != 0, std::memory_order_relaxed);
    if (fix >= 0) g_round3.store(fix != 0, std::memory_order_relaxed);
    LOG("[use-r] log %s, round 3's fixes %s", g_log_live.load() ? "on" : "off", g_round3.load() ? "on" : "off");
}

// The pad read (pad_play_rules): R as A where the game reads A off the pad itself
void aim_controls_pad(input::PadState& p) {
    static PadR r;
    bool mode = false;
    if (g_on.load(std::memory_order_relaxed) && g_pad_state.load(std::memory_order_relaxed)) {
        const uint8_t a = g_a_game.load(std::memory_order_relaxed);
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

void aim_controls_after_input(Cpu* c, uint32_t link) {
    if (g_zr_ours && playing(link) && (ld8(link + kItemTrigger) & kZR) && bow(item_out(link))) {
        // ZR where our kept "Switch Arrow" stood in for none: the game's own "can't" sound (setStickData's for a
        // refused item; mDoAud_seStart_noPos JA_SE_ITEM_TARGET_OUT). (Read here, as the trigger is fresh)
        Cpu call = *c;
        guest_call(&call, GC(0x025E1988), {0x883});
        if (log_on()) LOG("[use-r] ZR: the arrow can't be switched now (the game's \"can't\" sound)");
    }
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
    g_zr_ours = false;
    uint16_t item = 0;
    Word w = Word::none;
    bool pad = false;
    uint8_t b_said = 0;  // the action B says this step in A's place (A's same word goes)
    const bool round3 = g_round3.load(std::memory_order_relaxed);
    if (playing(link)) {
        const uint32_t proc = ld32(link + kCurProc), mode = ld32(link + kModeFlg);
        const bool boat = on_boat(), midair = (mode & kModeMidair) != 0;
        const uint8_t a = ld8(kGameInfo + kDoStatus), b = ld8(kGameInfo + kBStatus), zr = ld8(kGameInfo + kZrStatus);
        g_a_game.store(a, std::memory_order_relaxed);
        auto shown = [&](uint8_t act) {  // B says it; A's same word goes
            st8(kGameInfo + kBStatus, act);
            if (a == act) st8(kGameInfo + kDoStatus, 0);
            b_said = act;
        };
        item = item_out(link);
        w = word(item);
        if (!item) g_away = 0;
        if (g_away > 0) {
            // B put it away and the arm is still lowering it: the words are already the empty hand's (B the sword, no
            // "Back" or "Put Away" on A or B, nothing on R or ZR), not one more step of the item's
            g_away--;
            if (b == 0 || b == kActReturn || b == kActPutAway) st8(kGameInfo + kBStatus, kActSword);
            if (a == kActReturn || a == kActPutAway) st8(kGameInfo + kDoStatus, 0);
            if (zr == kActSwitchArrow) st8(kGameInfo + kZrStatus, 0);
            item = 0, w = Word::none;
        } else if (boat && proc == kProcCannon) item = kBombs, w = Word::fire, pad = true;
        else if (boat && proc == kProcCrane) item = kGrapplingHook, w = Word::salvage, pad = true;
        else if (proc == kProcGlide) w = Word::none, shown(kActCancel);
        else if (item == kBombs) {}
        else if (round3 && defending(proc) && !boat) {
            // ZR held, defending with the item in hand: B does nothing there, so neither the sword on B nor the game's
            // "Put Away" on A (it moved there from B for two steps as the defence began; measured 18 Dec, proc 0C:
            // A 08 B 35, then A 00 B 35 while held)
            if (b == kActSword || b == kActPutAway || b == kActReturn) st8(kGameInfo + kBStatus, 0);
            b_said = kActPutAway;  // (A's status stays the game's: only its word is not drawn)
        }
        else if (scope(item) && (proc == kProcScope || proc == 0x8A)) pad = item != kTelescope;
        else if (item && (aim_on_foot(proc) || aim_on_boat(proc))) {
            if (!midair) shown(kActReturn);
            // the bow's "Switch Arrow" (ZR): the game writes it each step the arrow can be switched and nothing while an
            // arrow is drawn or shot (checkNextActionBowReady 023EB208), so it blinked while R was held. Kept on through
            // the aim once shown (with magic left); ZR there gets the game's "can't" sound (the game itself ignores it)
            if (!bow(item)) g_zr_seen = false;
            else if (zr == kActSwitchArrow) g_zr_seen = true;
            else if (zr == 0 && g_zr_seen && magic() >= 1) {
                st8(kGameInfo + kZrStatus, kActSwitchArrow);
                g_zr_ours = true;
            }
        } else if (item) {
            // on the grappling hook's rope R lets go, as A's "Let Go" (0x16) does: R says it
            if (on_rope(proc)) w = item == kGrapplingHook && a == same_action(Word::let_go) ? Word::let_go : Word::none;
            else if (midair && item != kSkullHammer) w = Word::none;
            // the game's own B here is the sword or nothing: B is free for the put-away
            if (!midair && !on_rope(proc) && (mode & kModeItemChange) && (b == 0 || b == kActSword)) {
                g_b_away = true;
                shown(kActPutAway);
            } else if (round3 && !midair && !on_rope(proc) && !boat && b == kActSword) {
                // (round 3) the item in hand while Link is busy with it (the hammer's swing, procs 52 to 54, measured 18 Dec:
                // B the sword, A "Put Away" for the swing): B can't draw the sword there, so B says nothing rather than
                // flick from "Put Away" to the sword and back, and A's "Put Away" stays hidden
                st8(kGameInfo + kBStatus, 0);
                b_said = kActPutAway;
            }
        }
    }
    if (!playing(link) || !(item && (aim_on_foot(ld32(link + kCurProc)) || aim_on_boat(ld32(link + kCurProc))))) g_zr_seen = false;
    // one word per action: where R says it, A's same word is not drawn (the corner's and the bottom centre's prompt; A
    // still does it). Only drawn: the game's status stays, as its own checks read it (the boat fires its cannon only
    // while A's status is Fire 0x3F, d_a_ship.cpp:2881). (R's plate is lit by the meter hooks at the end of this file)
    // Round 3 (the owner 18 Dec: "fix it so A never flashes a hidden word during any transition"): the step the state ends in
    // (the bomb thrown, the rope let go, the leaf closed) can still have A's status for it, and the HUD draws A's word a
    // step after its status; either way A showed the word for a step. So the hiding outlasts the state: while A's status
    // is still the hidden action (up to kHideCap), then kHideLag steps more, unless the game gives A another action.
    {
        const uint8_t a_now = ld8(kGameInfo + kDoStatus), same = same_action(w);
        const uint8_t hide_now = same && a_now == same ? same : b_said;
        bool hide = false;
        if (!playing(link)) g_hidden_act = 0, g_hidden_left = 0;
        else if (!round3) {
            g_hidden_act = 0, g_hidden_left = 0;
            hide = same && a_now == same;
        } else {
            if (hide_now) g_hidden_act = hide_now, g_hidden_since = 0;
            else if (g_hidden_since < 1000) g_hidden_since++;
            if (g_hidden_act && a_now != 0 && a_now != g_hidden_act) {
                // the game has another word for A (the cannon put away: "Fire" to "Set Sail" in one step); the HUD still
                // draws the last step's word this step, so hidden if that was ("Fire" drawn one pass otherwise, 18 Dec)
                hide = g_hidden_left > 0;
                g_hidden_act = 0, g_hidden_left = 0;
            } else {
                if (g_hidden_act && (hide_now || (a_now == g_hidden_act && g_hidden_since <= kHideCap))) g_hidden_left = kHideLag;
                else if (g_hidden_left > 0) g_hidden_left--;
                if (g_hidden_left == 0) g_hidden_act = 0;
                hide = g_hidden_act != 0;
            }
        }
        g_hide_a.store(hide, std::memory_order_relaxed);
    }
    if (log_on() && is_link(link)) {
        static uint32_t last = ~0u;
        const uint32_t now = ld32(link + kCurProc) << 24 | uint32_t(ld8(kGameInfo + kDoStatus)) << 16 |
                             uint32_t(ld8(kGameInfo + kBStatus)) << 8 | uint32_t(g_hide_a.load()) << 6 | uint32_t(w);
        if (now != last)
            last = now, LOG("[use-r] step: proc %02X item %02X | A %02X B %02X ZR %02X | R word %u | A hidden %u (%02X, %d left)",
                            ld32(link + kCurProc), item, ld8(kGameInfo + kDoStatus), ld8(kGameInfo + kBStatus),
                            ld8(kGameInfo + kZrStatus), unsigned(w), unsigned(g_hide_a.load()), g_hidden_act, g_hidden_left);
    }
    if (item && log_on()) {
        static uint32_t last = ~0u;
        const uint32_t now = ld32(link + kCurProc) << 16 | item << 4 | uint32_t(w);
        if (now != last) last = now, LOG("[use-r] item %02X out, proc %02X, mode %08X: R word %u, A %02X, B %02X", item,
                                         ld32(link + kCurProc), ld32(link + kModeFlg), unsigned(w), ld8(kGameInfo + kDoStatus), ld8(kGameInfo + kBStatus));
    }
    if (!playing(link)) g_a_game.store(0, std::memory_order_relaxed);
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
std::string g_words[6];             // by Word (written before the state turns 2)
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
                // Let Go: the label the game's action table (USA 10491350, 8 bytes a code) gives A's rope code 0x16
                std::string let_go = "T_ACT_Command_10";
                if (const uint32_t p = ld32(GD(0x10491350) + 8 * uint32_t(same_action(Word::let_go))); p >= 0x10000000 && p < 0x10800000)
                    let_go.assign((const char*)mem::ptr(p), strnlen((const char*)mem::ptr(p), 32));
                const char* kLabels[6] = {nullptr, "T_ACT_Command_43", "T_ACT_Command_15", "T_ACT_Command_41", "T_ACT_Command_44", let_go.c_str()};
                for (int i = 1; i < 6; i++)
                    if (const auto it = texts.find(kLabels[i]); it != texts.end()) g_words[i] = it->second;
                LOG("[use-r] R's words: \"%s\", \"%s\", \"%s\", \"%s\", \"%s\" (%s) (CommandGuide_00.msbt), after %d tries", g_words[1].c_str(),
                    g_words[2].c_str(), g_words[3].c_str(), g_words[4].c_str(), g_words[5].c_str(), let_go.c_str(), tries + 1);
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

// (diagnostic, debug server "panefind NAME") the drawn panes with a name, for reading their fields with peek
namespace {
std::atomic<bool> g_find_on{false};
std::mutex g_find_mu;
std::string g_find_name;
std::vector<uint32_t> g_found;
std::atomic<bool> g_hide_on{false};
char g_hide_name[24] = {};
}  // namespace
void aim_controls_hide_pane(const std::string& name) {
    g_hide_on.store(false);
    std::snprintf(g_hide_name, sizeof g_hide_name, "%s", name.c_str());
    g_hide_on.store(!name.empty());
}
void aim_controls_find(const std::string& name) {
    std::lock_guard lk(g_find_mu);
    g_find_name = name.substr(0, 23), g_found.clear();
    g_find_on.store(!name.empty());
}
std::string aim_controls_found() {
    std::lock_guard lk(g_find_mu);
    std::string out;
    char line[128];
    for (const uint32_t p : g_found) {
        const uint32_t parent = ld32(p + 0x0C);
        std::snprintf(line, sizeof line, "%08X %-24.24s flags %02X alpha %02X parent %.24s\n", p, (const char*)mem::ptr(p + 0x80),
                      ld8(p + 0x44), ld8(p + 0x45), parent ? (const char*)mem::ptr(parent + 0x80) : "-");
        out += line;
    }
    return out.empty() ? "none drawn yet\n" : out;
}

// ---- the corner's action words in R's look (round 2, the owner 18 Dec: "make every command word we draw ... match Fire's size
// and outline colour"). The game draws them a little larger with a lighter, softer blue edge than R's word; with the mod on
// they are drawn here as R's is (the same font, size and edge), each where the game puts it: the button cluster's text
// panes (CommandGuide_00 T_Command*_00 on their button's picture), read as drawn (measured on ZeldaSW2 18 Dec, ZR "Stop":
// the UTF-16 text at +0xA4, its length +0xCE, the size +0x3C, the base position +0x47 and the text position +0xD0 (Cafe
// lyt: horizontal | vertical << 2; 0 centre, 1 left / top, 2 right / bottom), the line height +0xBC (38), the colours
// +0xAC, the global matrix +0x48 (the cluster's scale 0.8; x +0xC, y +0x1C from the screen's centre, y up)).
// Not the bottom centre's prompt (CommandA_00) nor the menus' (other parents), nor a word with a message code in it.
namespace {
constexpr int kWordPanes = 8;
constexpr const char* kWordPane[kWordPanes] = {"T_CommandA_00", "T_CommandB_00", "T_CommandX_00", "T_CommandY_00",
                                                "T_CommandZR_00", "T_CommandR_00", "T_CommandL_00", "T_CommandZL_00"};
constexpr const char* kWordParent[kWordPanes] = {"P_A_00", "P_B_00", "P_X_00", "P_Y_00", "P_ZR_00", "P_R_00", "P_L_00", "P_ZL_00"};
// R's word is 25.7 to the game's 30.4 high line (its line 38 x the cluster's 0.8): every word at that ratio of its own
constexpr float kOurSize = 25.7f / 30.4f;
struct GameWord {
    std::string text;
    float x = 0, y = 0, size = 0, fade = 0;  // the anchor (TV units, 1280 x 720): x by `align`, y the line's centre
    int align = 0;                            // 0 centre, 1 left, 2 right
    uint32_t rgb = 0xFFFFFF;
    uint64_t pass = 0;
};
GameWord g_game_words[kWordPanes];        // (g_plate_mu)
std::atomic<bool> g_restyle{false};       // the service draws the corner's words now (the mod on, in the game)

int word_pane(uint32_t pane) {
    const char* n = (const char*)mem::ptr(pane + 0x80);
    if (std::strncmp(n, "T_Command", 9) != 0) return -1;
    const uint32_t parent = ld32(pane + 0x0C);
    if (!guest(parent, 0xA0)) return -1;
    for (int i = 0; i < kWordPanes; i++)
        if (named(pane, kWordPane[i])) return named(parent, kWordParent[i]) ? i : -1;
    return -1;
}
void utf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) out += char(cp);
    else if (cp < 0x800) out += char(0xC0 | cp >> 6), out += char(0x80 | (cp & 0x3F));
    else out += char(0xE0 | cp >> 12), out += char(0x80 | (cp >> 6 & 0x3F)), out += char(0x80 | (cp & 0x3F));
}
// true: noted, and the game's own drawing is skipped
bool note_word(int i, uint32_t pane, bool (*on_tv)(uint32_t root)) {
    constexpr uint32_t kParent = 0x0C, kFlags = 0x44, kAlpha = 0x45, kBase = 0x47, kGlobal = 0x48, kSize = 0x3C, kText = 0xA4,
                       kTop = 0xAC, kLine = 0xBC, kLength = 0xCE, kTextPos = 0xD0;
    if (!(ld8(pane + kFlags) & 1)) return false;
    float fade = ld8(pane + kAlpha) / 255.f;
    uint32_t root = pane;
    for (int d = 0; d < 32 && guest(ld32(root + kParent), 0x90); d++) {
        root = ld32(root + kParent);
        if (!(ld8(root + kFlags) & 1)) return false;
        if (ld8(root + kFlags) & 2) fade *= ld8(root + kAlpha) / 255.f;
    }
    if (!on_tv(root)) return false;
    const uint32_t text = ld32(pane + kText), length = ld16(pane + kLength);
    if (!length || length > 64 || text < mem::kMem2Start || text + 2 * length > mem::kMem2End || (text & 1)) return false;
    std::string word;
    for (uint32_t k = 0; k < length; k++) {
        const uint32_t cp = ld16(text + 2 * k);
        if (cp < 0x20 || (cp >= 0xD800 && cp <= 0xF8FF)) return false;  // a message code, a button picture: the game's
        utf8(word, cp);
    }
    const float m00 = (float)ldf32(pane + kGlobal), m11 = (float)ldf32(pane + kGlobal + 0x14);
    const float tx = (float)ldf32(pane + kGlobal + 0xC), ty = (float)ldf32(pane + kGlobal + 0x1C);
    const float w = (float)ldf32(pane + kSize), h = (float)ldf32(pane + kSize + 4), line = (float)ldf32(pane + kLine);
    if (!std::isfinite(m00 + m11 + tx + ty + w + h + line) || m11 <= 0 || line <= 0) return false;
    const int base = ld8(pane + kBase), pos = ld8(pane + kTextPos);
    // the pane's box from its origin (y up), then the line in it
    const int bh = base & 3, bv = base >> 2 & 3, th = pos & 3, tv = pos >> 2 & 3;
    const float left = bh == 1 ? 0 : bh == 2 ? -w : -w / 2, top = bv == 1 ? 0 : bv == 2 ? h : h / 2;
    const float ax = th == 1 ? left : th == 2 ? left + w : left + w / 2;
    const float ay = tv == 1 ? top - line / 2 : tv == 2 ? top - h + line / 2 : top - h / 2;
    const uint32_t colour = ld32(pane + kTop);
    std::lock_guard lk(g_plate_mu);
    GameWord& g = g_game_words[i];
    g.text = std::move(word);
    g.x = 640 + tx + m00 * ax, g.y = 360 - (ty + m11 * ay);
    g.size = kOurSize * line * m11;
    g.fade = fade * (colour & 0xFF) / 255.f;
    g.align = th == 1 ? 1 : th == 2 ? 2 : 0;
    g.rgb = colour >> 8;
    g.pass = g_pass.load(std::memory_order_relaxed);
    return true;
}
}  // namespace

// Pane::Draw (aspect.cpp), every pane: true, the pane is not drawn (R's item picture while another item is out, the
// corner's action words while drawn in R's look)
bool aim_controls_pane(uint32_t pane, bool (*on_tv)(uint32_t root)) {
    {
        const char* n = (const char*)mem::ptr(pane + 0x80);
        const bool hide = g_on.load(std::memory_order_relaxed) && g_hide_a.load(std::memory_order_relaxed);
        if (n[0] == 'L' && hide && named(pane, "L_CommandA_00")) return true;  // the bottom centre's "A ..." prompt
        if (n[0] == 'T' && n[1] == '_' && n[2] == 'C') {
            const int i = word_pane(pane);
            if (i == 0 && hide) {  // A's word in the corner
                std::lock_guard lk(g_plate_mu);
                g_game_words[0].pass = 0;  // (nor the word noted before: R's look keeps a word 3 passes)
                return true;
            }
            if (i >= 0 && g_restyle.load(std::memory_order_relaxed) && !button_glyphs::words_tinted()) return note_word(i, pane, on_tv);
        }
    }
    if (g_find_on.load(std::memory_order_relaxed)) {
        std::lock_guard lk(g_find_mu);
        if (g_find_name[0] == '>') {  // ">NAME": every pane drawn under a pane named NAME, with its depth below it
            int depth = 0;
            for (uint32_t p = pane; depth < 32 && guest(p, 0xA0); p = ld32(p + 0x0C), depth++)
                if (named(p, g_find_name.c_str() + 1)) {
                    if (g_found.size() < 64 && std::find(g_found.begin(), g_found.end(), pane) == g_found.end())
                        g_found.push_back(pane);
                    break;
                }
        } else if (named(pane, g_find_name.c_str()) && g_found.size() < 16 &&
                   std::find(g_found.begin(), g_found.end(), pane) == g_found.end())
            g_found.push_back(pane);
    }
    if (g_hide_on.load(std::memory_order_relaxed) && named(pane, g_hide_name)) return true;  // (diagnostic, "panehide NAME")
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
        g_word.store(0), g_hide_r.store(false), g_pad_state.store(false), g_restyle.store(false), g_hide_a.store(false);
        return none();
    }
    g_restyle.store(true, std::memory_order_relaxed);
    const Word w = Word(g_word.load(std::memory_order_relaxed));
    Plate plate;
    GameWord words[kWordPanes];
    {
        std::lock_guard lk(g_plate_mu);
        plate = g_plate;
        for (int i = 0; i < kWordPanes; i++)
            if (g_game_words[i].pass + 3 >= pass && g_game_words[i].fade > 0) words[i] = g_game_words[i];
    }
    if (log_on()) {  // (round 3) what A's word draws, a line a change: the flashes
        static std::string last = "-";
        char line[96];
        std::snprintf(line, sizeof line, "\"%s\" %.1f (hiding %u)", words[0].text.c_str(), words[0].text.empty() ? 0.f : words[0].fade,
                      unsigned(g_hide_a.load(std::memory_order_relaxed)));
        if (last != line) last = line, LOG("[use-r] pass %llu: A draws %s", (unsigned long long)pass, line);
    }
    namespace font = story_notebook::font;
    g_look.ui = &story_notebook::game_ui();
    struct Wanted {
        hud::Command t;
        int align;  // 0 centre, 1 left, 2 right (at t.x)
    };
    std::vector<Wanted> todo;
    std::vector<std::string> todo_text;
    // the game's corner words, as R's
    for (const GameWord& g : words) {
        if (g.text.empty() || g.size <= 0) continue;
        hud::Command t;
        t.kind = hud::Command::Text;
        t.anchor = hud::Anchor::Center;
        t.text = font::kBold + font::kBlueEdge + g.text, t.size = g.size;
        t.x = g.x, t.y = g.y - g.size / 2;  // (x: moved by the width below)
        t.rgba = g.rgb << 8 | uint32_t(std::min(1.f, g.fade) * 255.f + 0.5f);
        todo.push_back({t, g.align});
    }
    // R's own word: as the HUD writes ZR's word on its plate (measured on ZeldaSW2 17 Dec: right-aligned at x 1230, the
    // plate's centre at 1202; the letters' centre about 10 under the plate's; the size 25.7, calculated from "Switch Arrow"
    // 145 wide, bow_stock.png). With R's own item its picture and count are on the plate: the word goes under them, at the
    // right
    constexpr float kSize = 25.7f, kRight = 28, kDown = 10, kOwnRight = 50, kOwnDown = 46;
    const bool own = !g_hide_r.load(std::memory_order_relaxed);
    const std::string& word = w == Word::none ? std::string() : shown_word(w);
    if (!word.empty() && ctx.has(playctx::kInPlay) && plate.pass + 3 >= pass && plate.fade > 0) {
        hud::Command t;
        t.kind = hud::Command::Text;
        t.anchor = hud::Anchor::Center;
        t.text = font::kBold + font::kBlueEdge + word, t.size = kSize;
        t.x = plate.x + (own ? kOwnRight : kRight), t.y = plate.y + (own ? kOwnDown : kDown) - kSize / 2;
        t.rgba = 0xFFFFFF00u | uint32_t(std::min(1.f, plate.fade) * 255.f + 0.5f);
        todo.push_back({t, 2});
    }
    if (todo.empty()) return none();
    for (const auto& want : todo) todo_text.push_back(want.t.text);
    g_look.load_glyphs(c, todo_text);
    std::vector<hud::Command> placed;
    float width = 0;
    for (const auto& want : todo) {
        hud::Command t = want.t;
        const float tw = g_look.measure(font::plain_text(t.text), t.size);
        if (tw <= 0) continue;  // (the glyphs aren't there yet: the next pass)
        if (want.align == 2) t.x -= tw;
        else if (want.align == 0) t.x -= tw / 2;
        if (&want == &todo.back() && !word.empty()) width = tw;
        placed.push_back(t);
    }
    if (placed.empty()) return;
    auto& store = hud::store();
    std::vector<hud::Handle> images;
    std::vector<hud::Command> texts = g_look.render(placed, images, 0);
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
        if (now != last && !word.empty())
            last = now, LOG("[use-r] R says \"%s\" (%.0f wide) at plate (%.0f, %.0f), %s", word.c_str(), width, plate.x, plate.y,
                            own ? "under its own item" : "its item hidden");
    }
}

void aim_controls_reset() {  // a state load
    g_prev_r = g_released = g_b_away = false;
    g_b_back = g_throw = 0;
    g_scope_steps = g_away = 0;
    g_zr_seen = g_zr_ours = false;
    g_word.store(0), g_hide_r.store(false), g_pad_state.store(false), g_a_game.store(0), g_hide_a.store(false);
    g_hidden_act = 0, g_hidden_left = 0, g_hidden_since = 0;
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
    if (done) g_away = kAwaySteps;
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
        g_b_back = 0, g_scope_steps = 0, g_away = kAwaySteps;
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

// ---- Plain A button (the owner 18 Dec: "hide the ring around the A button in play. Make it a setting (on by default)") ----
// The ring is the A button's seat, W_SetSeatA_00 (the HUD's N_All_00): a window pane drawn under the button P_A_00 and
// its word, a little larger, so its rim shows around the button (measured on ZeldaSW2 18 Dec: not drawing it leaves a
// bare button; holding its content colours transparent changed nothing, the rim is not drawn with them). So the seat
// itself is not drawn and its children are drawn in its place (aspect.cpp), as its own Draw would after itself.
namespace {
std::atomic<bool> g_plain_a{true};
}
bool plain_a_button() { return g_plain_a.load(std::memory_order_relaxed); }
void set_plain_a_button(bool on) {
    g_plain_a.store(on, std::memory_order_relaxed);
    LOG("[plain-a] Plain A button: %s", on ? "on" : "off");
}
bool plain_a_seat(uint32_t pane) {
    if (!g_plain_a.load(std::memory_order_relaxed)) return false;
    const char* n = (const char*)mem::ptr(pane + 0x80);
    if (n[0] != 'W' || std::strncmp(n, "W_SetSeatA_00", 24) != 0) return false;
    const uint32_t parent = ld32(pane + 0x0C);
    return guest(parent, 0xA0) && named(parent, "N_All_00");
}

}  // namespace mods

extern "C" void hook_023EACD4(Cpu* c) {
    if (!mods::aim_b_back(c, c->r[3])) f_023EACD4_orig(c);
}
extern "C" void hook_023EFB68(Cpu* c) {
    if (!mods::aim_b_put_away(c, c->r[3])) f_023EFB68_orig(c);
}
extern "C" void hook_023EA1AC(Cpu* c) { mods::aim_bomb_throw(c, c->r[3]); }

// R's plate lit where R does something: dMeter_xyMove (02599584) asks meterItemDim (02592144, dMeter_itemAlphaCheckHD) for
// X's, Y's and then R's own item, in that order (d_meter_02.cpp:1339), and dims what can't be used now; on the rope only the
// grappling hook can (d_meter_00.cpp:284), so R's plate was dimmed while R let go. Its third answer is "lit" while R has a word
namespace {
thread_local int t_dim_call = -1;
}
extern "C" void hook_02599584(Cpu* c) {
    t_dim_call = 0;
    f_02599584_orig(c);
    t_dim_call = -1;
}
extern "C" void hook_02592144(Cpu* c) {
    const int call = t_dim_call >= 0 ? t_dim_call++ : -1;
    f_02592144_orig(c);
    if (call == 2 && mods::aim_controls() && mods::aim_controls_r_word()) c->r[3] = 0;
}

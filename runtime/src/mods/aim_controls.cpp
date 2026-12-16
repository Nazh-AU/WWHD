// (this fork, 2026-12-17) Aim with L, put away with B: while Link aims an item (bow, boomerang, hookshot, grappling
// hook), the L button fires it as its own button does, and B puts it away (as A "Back" does) instead of drawing the
// sword. On by default (the owner's rules, 17 Dec: L fires for items brought out with the d-pad and with X / Y / R; B puts
// the item away; A also still does; the HUD shows "B Back"). The game's own code does every action:
//
// - L: the game's "L" (Link's bit 0x20) is targeting, ZL on the Switch, and the port strips the Switch L in play
//   (input_map::play_buttons). Its state is noted before that (controller_play.cpp pad_play_rules), and after
//   setStickData (023F32E4) it counts as the ready item's own button (mReadyItemBtn 0x68D9: X 0x04, Y 0x08, R 0x10,
//   the fourth button 0x80) in mItemButton (held, 0x690E) and mItemTrigger (pressed, 0x690D). The bow draws while
//   it is held and shoots on letting go (023EB208 checkNextActionBowReady, !bowButton()), the hookshot fires on the
//   trigger (itemTrigger, d_a_player_main_02.cpp:2437), the grappling hook throws on letting go after a hold
//   (023EC084), the boomerang on the pad's release word (023EB510; site 023EB548 gets the button's release bit).
// - B: in the aim states on foot (not in mid-air) B's trigger and hold bits are taken out after setStickData (no
//   sword: d_a_player_main_03.cpp:783), and the put-away the aim states call each step (cancelItemUpperReadyAnime
//   023EACD4: the do status RETURN and A's trigger) runs as for A, through the game's own code (its sound, the arm,
//   procWait_init). B's status on the HUD is RETURN ("Back", gameInfo + 0x5BB6 = 7, as procSubjectivity 02417040).
//
// Left as the game has them: the hookshot in flight and the grappling rope out (B was ignored or lets go; nothing
// calls the put-away there), Deku Leaf, Skull Hammer, bombs, pots, bottles, boots, Magic Armor, Picto Box, telescope,
// the Wind Waker (not aim states), aiming in mid-air (B stays the game's), the boat's cannon and salvage arm, the
// bow mini-game (demo 0x44). On the boat (bow, hookshot, boomerang: B already puts away there, 02432B28) L fires and
// B shows "Back". With the moon-jump cheat on the same input as L, L jumps (the cheat wins).

#include <atomic>
#include <cstdint>

#include "guest_addr.h"
#include "../input.h"
#include "mods.h"
#include "runtime.h"

extern "C" void f_023EACD4_orig(Cpu*);

namespace mods {
namespace {
const uint32_t kGameInfo = GD(0x1046F0B0);
constexpr uint32_t kPlayer = 0x5B2C, kLinkSize = 0x8284;
constexpr uint32_t kDoStatus = 0x5BB7, kBStatus = 0x5BB6;  // play.mDoStatus (A), play.mAStatus (HD: B)
constexpr uint8_t kReturn = 7;                              // dActStts_RETURN_e: "Back"
constexpr uint32_t kCurProc = 0x65F0, kModeFlg = 0x6A70, kModeMidair = 0x2;
constexpr uint32_t kReadyItemBtn = 0x68D9, kItemTrigger = 0x690D, kItemButton = 0x690E;
constexpr uint8_t kBBits = 0x02;

std::atomic<bool> g_on{true};
std::atomic<bool> g_l{false};  // the L input now (the pad read, before the play rules take it out)
bool g_prev_l = false;         // (the game thread: Link's steps)
bool g_l_released = false;     // L let go this step, while aiming: the boomerang's release
uint32_t g_b_back = 0;         // Link, when B asked this step for the put-away

// The aim states (daPyProc ids: d_a_player_main_02.h:459-481, 1034-1042)
bool aim_on_foot(uint32_t proc) {
    switch (proc) {
    case 0x94: case 0x95:  // bow: first person, moving (locked on)
    case 0x80: case 0x81:  // boomerang
    case 0x83: case 0x84:  // hookshot
    case 0x76: case 0x7D:  // grappling hook: aiming
        return true;
    default:
        return false;
    }
}
bool aim_on_boat(uint32_t proc) { return proc >= 0x8B && proc <= 0x8D; }  // SHIP_BOOMERANG, _HOOKSHOT, _BOW
uint8_t button_bit(uint8_t btn) { return btn == 0 ? 0x04 : btn == 1 ? 0x08 : btn == 2 ? 0x10 : 0x80; }
uint32_t release_bit(uint8_t btn) { return btn == 0 ? 0x08 : btn == 1 ? 0x10 : 0x4000; }  // 023EB510's tests
bool is_link(uint32_t link) {
    return link && (link & 3) == 0 && link >= mem::kMem2Start && link + kLinkSize <= mem::kMem2End &&
           ld32(kGameInfo + kPlayer) == link;
}
}  // namespace

bool aim_controls() { return g_on.load(std::memory_order_relaxed); }
void set_aim_controls(bool on) {
    g_on.store(on, std::memory_order_relaxed);
    LOG("[aim] Aim with L, put away with B: %s", on ? "on" : "off");
}

void aim_controls_pad(const input::PadState& p) {
    bool l = (p.buttons & input::kL) != 0;
    if (l && infinite(kMoonJump) && (p.virt & input::kVirtMoonJump)) l = false;  // the moon jump on the same input wins
    g_l.store(l, std::memory_order_relaxed);
}

void aim_controls_after_input(Cpu*, uint32_t link) {
    g_b_back = 0;
    g_l_released = false;
    const bool l = g_l.load(std::memory_order_relaxed);
    const bool was = g_prev_l;
    g_prev_l = l;
    if (!g_on.load(std::memory_order_relaxed) || !is_link(link)) return;
    const uint32_t proc = ld32(link + kCurProc);
    const bool foot = aim_on_foot(proc), boat = aim_on_boat(proc);
    if (!foot && !boat) return;
    const uint8_t btn = ld8(link + kReadyItemBtn), bit = button_bit(btn);
    if (l) st8(link + kItemButton, ld8(link + kItemButton) | bit);
    if (l && !was) {
        st8(link + kItemTrigger, ld8(link + kItemTrigger) | bit);
        if (dpad_items_log_on()) LOG("[aim] L fires: proc %02X, button %u", proc, btn);
    }
    if (!l && was) g_l_released = true;
    if (foot && !(ld32(link + kModeFlg) & kModeMidair)) {
        const uint8_t trig = ld8(link + kItemTrigger);
        if (trig & kBBits) g_b_back = link;
        st8(link + kItemTrigger, trig & ~kBBits);
        st8(link + kItemButton, ld8(link + kItemButton) & ~kBBits);
        st8(kGameInfo + kBStatus, kReturn);
    } else if (boat) {
        st8(kGameInfo + kBStatus, kReturn);
    }
}

uint32_t g_b_back_link() { return g_b_back; }
void aim_b_back_done(bool put_away) {
    g_b_back = 0;
    if (dpad_items_log_on()) LOG("[aim] B: %s", put_away ? "put away" : "the game's put-away did not act");
}

void aim_controls_boomerang_release(Cpu* c) {
    if (!g_l_released || !g_on.load(std::memory_order_relaxed) || !is_link(c->r[31])) return;
    c->r[8] |= release_bit(ld8(c->r[31] + kReadyItemBtn));
    if (dpad_items_log_on()) LOG("[aim] L let go: the boomerang's release");
}

}  // namespace mods

// daPy_lk_c::cancelItemUpperReadyAnime (023EACD4): the put-away the aim states call each step, which acts when the do
// status is RETURN and A was pressed. B asked for it this step: the call made as for A (the do status and A's trigger
// set for it, then put back), so the game's own sound, arm and procWait_init run.
extern "C" void hook_023EACD4(Cpu* c) {
    const uint32_t link = c->r[3];
    if (!link || link != mods::g_b_back_link()) {
        f_023EACD4_orig(c);
        return;
    }
    static const uint32_t kInfo = GD(0x1046F0B0);
    const uint8_t was_do = ld8(kInfo + 0x5BB7), was_trig = ld8(link + 0x690D);
    st8(kInfo + 0x5BB7, 7);
    st8(link + 0x690D, was_trig | 0x01);
    f_023EACD4_orig(c);
    st8(kInfo + 0x5BB7, was_do);
    st8(link + 0x690D, (ld8(link + 0x690D) & ~0x01) | (was_trig & 0x01));
    mods::aim_b_back_done(c->r[3] != 0);
}

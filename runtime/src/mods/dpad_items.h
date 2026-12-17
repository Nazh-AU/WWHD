// SPDX-License-Identifier: MPL-2.0
// D-pad items (this fork, 2026-12-17; Mods tab "D-pad items", on by default): d-pad left, right and down hold
// items on foot, as X, Y and R do. Up stays the Wind Waker; on the boat every direction keeps the game's own use.
// Research and the choices: records/research/dpad_items_plan.md (the owner's copy, outside the repository).
//
// How a press is used: the game's own fourth item button. HD's daPy_lk_c::setStickData (023F32E4) puts the
// d-pad's item on select slot 3 itself (d-pad up on foot: the Wind Waker; on the boat left / right: bombs /
// the grappling hook): it writes the save's select_item[3] (save info + 0x2C) with the item's slot, copies the
// slot's item into the play copy (gameInfo + 0x5BBE, play + 0x491E) and sets Link's mItemTrigger bit 0x80
// (held: mItemButton 0x80), only while the play's mButtonMode (gameInfo + 0x5BCC) has 0x40 and Link's
// mTinkleHoverTimer (+0x699C) is 0. checkItemChangeFromButton (023EFB68) then calls checkNewItemChange(3), and
// everything after is the game's: its rules for swimming, climbing, crawling, carrying, the rope and the rest.
// The mod does the same for its directions, right after the game's own read (dpad_items.cpp).
// Two places treat button 3 as R because the game's own d-pad items never needed them; for our items only:
//   - itemButton (023E8C74), "the ready item's button is held": button 3 reads R's 0x10 (recompiled code
//     023E8C8C..023E8CA0); answered with 0x80 (the bow, the hookshot, the grappling hook, the Deku Leaf);
//   - checkNextActionBoomerangReady (023EB510): button 3 takes R's release bit (0x4000) of the pad's release
//     word (site 023EB548); given our direction's release instead.
//
// Assigning (the Items screen): hold L and press left, right or down on an item. L is held back from the game
// while it is down and reaches it as a short press when let go without a direction. The press asks the game
// which key X would take (an X press; hdMenuMain_c::getSelectedItemValue 0268F420 answers): that key goes on
// the direction and the game is told "none", so nothing lifts and X keeps its item. "None" from the game (an
// empty place, or something no button takes) clears the direction. An item lives on one button: a key on
// another direction or on X / Y / R swaps with the direction's old one, as the game's screen swaps X / Y / R.
//
// Saving: the three keys per Quest Log are port settings (settings.ini, mod.dpad-items.log1..3); nothing of
// the game's save is written but select_item[3], which the game itself rewrites before every slot-3 use.
// A key is a place in the save (an inventory slot holds one kind of item: the Wind Waker's is 2, the bombs'
// 0xD, the grappling hook's 3, as setStickData puts them on slot 3; the bags' places hold their contents), so a
// direction is used and drawn only while the save has something in that place: a key left from another file
// shows empty and does nothing. An erased or new Quest Log's choices are cleared (initdata_to_card 025BAC50).
//
// This header is pure (no game, no host): dpad_items_test checks it.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>

namespace mods::dpad {

constexpr int kDirs = 3;  // left, right, down
// VPAD bits (input.h)
constexpr uint32_t kLeft = 0x0800, kRight = 0x0400, kDown = 0x0100, kUp = 0x0200, kL = 0x0020, kX = 0x2000;
constexpr uint32_t kDirBits[kDirs] = {kLeft, kRight, kDown};
constexpr uint32_t kAllDirs = kLeft | kRight | kDown;
constexpr uint8_t kNone = 0xFF;
inline const char* dir_name(int d) { return d == 0 ? "left" : d == 1 ? "right" : d == 2 ? "down" : "?"; }

// ---- the save (dSv_player_c = save info + 0x20) ----
// dSv_player_item_c::getItem over the inventory and the three bags, as setStickData's copy does it
// (inline in 023F32E4): inventory 0..0x14 at +0x3C, spoils 0x18.. at +0x76, bait 0x24.. at +0x7E, delivery
// 0x30.. at +0x86; any other key holds nothing
inline int key_offset(uint8_t key) {
    if (key < 0x15) return 0x3C + key;
    if (key >= 0x18 && key < 0x20) return 0x5E + key;
    if (key >= 0x24 && key < 0x2C) return 0x5A + key;
    if (key >= 0x30 && key < 0x38) return 0x56 + key;
    return -1;
}
template <class Mem>
uint8_t item_of_key(const Mem& m, uint32_t player, uint8_t key) {
    const int o = key_offset(key);
    return o < 0 ? kNone : m.u8(player + uint32_t(o));
}

// ---- the three keys ----
struct Keys {
    uint8_t k[kDirs] = {kNone, kNone, kNone};
    bool operator==(const Keys& o) const { return k[0] == o.k[0] && k[1] == o.k[1] && k[2] == o.k[2]; }
};
inline std::string format(const Keys& s) {
    char b[16];
    std::snprintf(b, sizeof b, "%02X,%02X,%02X", s.k[0], s.k[1], s.k[2]);
    return b;
}
// "LL,RR,DD" (hex); a key no slot holds becomes none; false (and none) for anything else
inline bool parse(const std::string& t, Keys& s) {
    s = Keys{};
    unsigned v[kDirs];
    char tail;
    if (std::sscanf(t.c_str(), "%2x,%2x,%2x%c", &v[0], &v[1], &v[2], &tail) != 3) return false;
    for (int d = 0; d < kDirs; d++) s.k[d] = key_offset(uint8_t(v[d])) >= 0 ? uint8_t(v[d]) : kNone;
    return true;
}

// Put `key` on direction `dir`. `xyr`: the save's X / Y / R keys. An item lives on one button: the button it came
// from is left empty (Round 7, the owner: "leave the button it came from BLANK, instead of filling it with the other
// button's item", for all seven buttons): another direction with the same key loses it; on X, Y or R, that button is
// emptied (returned so the caller writes the save and the play copy). kNone clears the direction.
struct Swap {
    int button = -1;          // X / Y / R (0..2) that takes `key_for_button`, -1 none
    uint8_t key_for_button = kNone;
};
inline Swap assign(Keys& s, int dir, uint8_t key, const uint8_t xyr[3]) {
    Swap out;
    if (dir < 0 || dir >= kDirs) return out;
    const uint8_t old = s.k[dir];
    if (key == kNone || key_offset(key) < 0) {
        s.k[dir] = kNone;
        return out;
    }
    if (key == old) return out;
    for (int d = 0; d < kDirs; d++)
        if (d != dir && s.k[d] == key) s.k[d] = kNone;
    for (int b = 0; b < 3; b++)
        if (xyr[b] == key) {
            out.button = b;
            out.key_for_button = kNone;
            break;
        }
    s.k[dir] = key;
    return out;
}

// ---- a press on foot (each logic step, after the game's own read) ----
struct Step {
    uint32_t pressed = 0;    // directions newly pressed since the last step (VPAD bits)
    bool eligible = false;   // on foot in play (dpad_items.cpp: not the boat, a menu, an event, the Picto Box...)
    bool fourth_ok = false;  // the game takes its fourth button now: mButtonMode & 0x40, no Tingle hover
    uint32_t blocked = 0;    // directions another mod has (hd-minimap's keys)
};
// The direction whose item is used now, -1 none: the first newly pressed one (left, right, down) that holds an
// item. `items`: the items of the keys now (kNone: empty, or the slot's item is gone).
inline int fire(const Step& in, const uint8_t items[kDirs]) {
    if (!in.eligible || !in.fourth_ok) return -1;
    for (int d = 0; d < kDirs; d++)
        if ((in.pressed & kDirBits[d]) && !(in.blocked & kDirBits[d]) && items[d] != kNone) return d;
    return -1;
}

// ---- the Items screen: L + a direction ----
// L is held back while down; a direction pressed with it (newly) is an assignment: the direction is hidden from
// the game, X is pressed for kXReads reads (the game answers which key X would take), and L never reaches the
// game for that hold. L let go without one: a short L press (kLReads reads), as the game would have had it.
struct Menu {
    static constexpr int kXReads = 2, kLReads = 2;
    bool l_down = false, l_used = false;
    uint32_t prev_dirs = 0;
    int x_reads = 0, l_reads = 0;
    void reset() { *this = Menu{}; }
    // `items_page`: the Items screen has the controller. Returns the direction to assign, -1 none.
    int filter(uint32_t& buttons, bool items_page) {
        const uint32_t dirs = buttons & kAllDirs;
        const uint32_t fresh = dirs & ~prev_dirs;
        prev_dirs = dirs;
        int armed = -1;
        if (!items_page) {
            // left the screen: an L still held back goes through as it is from now on
            l_down = l_used = false;
            x_reads = l_reads = 0;
            return -1;
        }
        const bool l = (buttons & kL) != 0;
        if (l && !l_down) l_down = true, l_used = false;
        if (l_down) {
            if (l) {
                buttons &= ~kL;
                for (int d = 0; d < kDirs; d++)
                    if (fresh & kDirBits[d]) {
                        armed = d;
                        l_used = true;
                        x_reads = kXReads;
                        break;
                    }
                buttons &= ~kAllDirs;  // the cursor stays while L is down
            } else {
                l_down = false;
                if (!l_used) l_reads = kLReads;
            }
        }
        if (l_reads > 0) buttons |= kL, l_reads--;
        if (x_reads > 0) buttons |= kX, x_reads--;
        return armed;
    }
};

}  // namespace mods::dpad

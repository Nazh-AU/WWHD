// SPDX-License-Identifier: MPL-2.0
// (this fork, 2026-12-18) The rules of "Use items with R" (aim_controls.cpp), without the game: which item counts as
// "out", what R does with it, and where R's press goes. Pure, for aim_rules_test.cpp.
#pragma once
#include <cstdint>

namespace mods::aimrules {

// Link's buttons (mItemTrigger / mItemButton, setStickData 023F32E4)
constexpr uint8_t kA = 0x01, kB = 0x02, kX = 0x04, kY = 0x08, kR = 0x10, kZL = 0x20, kZR = 0x40, kFourth = 0x80;

// dItemNo: the items R uses while they are out
constexpr uint16_t kTelescope = 0x20, kPictoBox = 0x23, kGrapplingHook = 0x25, kDeluxePictoBox = 0x26, kBow = 0x27,
                   kBoomerang = 0x2D, kHookshot = 0x2F, kBombs = 0x31, kSkullHammer = 0x33, kDekuLeaf = 0x34,
                   kBowFireIce = 0x35, kBowLight = 0x36, kEmptyBottle = 0x50;

enum class Word : uint8_t { none, fire, thrown, swing, salvage, let_go };  // R's word on the HUD
// A's action code (dActionStatus) with the same word as R's: A's is hidden, one word per action (A still does it).
// Fire 0x3F (the cannon), Throw 0x0E (a held bomb), Salvage 0x40 (the salvage arm), Let Go 0x16 (the rope)
constexpr uint8_t same_action(Word w) {
    switch (w) {
    case Word::fire: return 0x3F;
    case Word::thrown: return 0x0E;
    case Word::salvage: return 0x40;
    case Word::let_go: return 0x16;
    default: return 0;
    }
}

constexpr bool bow(uint16_t item) { return item == kBow || item == kBowFireIce || item == kBowLight; }
constexpr bool scope(uint16_t item) { return item == kTelescope || item == kPictoBox || item == kDeluxePictoBox; }
// Not here, so R stays its own slot's button: the sword (0x103), an enemy's weapon (0x101), nothing (0x100), the Wind
// Waker (0x22), what is used at once (full bottles, bait, pears, letters) and what is worn (Iron Boots, Magic Armor)
constexpr bool usable(uint16_t item) {
    return bow(item) || scope(item) || item == kGrapplingHook || item == kBoomerang || item == kHookshot ||
           item == kSkullHammer || item == kDekuLeaf || item == kEmptyBottle;
}
constexpr Word word(uint16_t item) {
    if (bow(item) || item == kHookshot) return Word::fire;
    if (item == kBoomerang || item == kGrapplingHook || item == kBombs) return Word::thrown;
    if (item == kSkullHammer || item == kDekuLeaf || item == kEmptyBottle) return Word::swing;
    return Word::none;
}

// The aim states (daPyProc ids: d_a_player_main_02.h:459-481, 1034-1042)
constexpr bool aim_on_foot(uint32_t proc) {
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
constexpr bool aim_on_boat(uint32_t proc) { return proc >= 0x8B && proc <= 0x8D; }  // SHIP_BOOMERANG, _HOOKSHOT, _BOW
constexpr uint32_t kProcScope = 0x00, kProcRopeSwing = 0x78, kProcGlide = 0x93, kProcCannon = 0x8E, kProcCrane = 0x8F;
// on the grappling rope (ready to swing, swinging, hanging, climbing), or pulled by the hookshot
constexpr bool on_rope(uint32_t proc) { return (proc >= 0x77 && proc <= 0x7C) || proc == 0x7E || proc == 0x7F || proc == 0x85; }
// ZR held, defending (CROUCH_DEFENSE 0x0C, CROUCH_DEFENSE_SLIP 0x0D: d_a_player_main.h's daPyProc ids); not CROUCH 0x0E
constexpr bool defending(uint32_t proc) { return proc == 0x0C || proc == 0x0D; }

// The button the item is on (0 X, 1 Y, 2 R, 3 the fourth, 4 the boat's A): the game's own ready button when it holds
// the item, else the first of the four that does, else the ready button as it is
constexpr uint8_t slot_of(uint16_t item, uint8_t ready, const uint8_t select[5]) {
    if (ready < 5 && select[ready] == item) return ready;
    for (uint8_t s = 0; s < 4; s++)
        if (select[s] == item) return s;
    return ready;
}
constexpr uint8_t slot_bit(uint8_t slot) {
    return slot == 0 ? kX : slot == 1 ? kY : slot == 2 ? kR : slot == 3 ? kFourth : kA;
}
// play mButtonMode's bit that lets the button through (setStickData)
constexpr uint8_t mode_bit(uint8_t slot) {
    return slot == 0 ? 0x04 : slot == 1 ? 0x08 : slot == 2 ? 0x20 : slot == 3 ? 0x40 : 0x01;
}
// the sead pad's release word as the boomerang reads it (023EB510): X, Y, anything else R
constexpr uint32_t release_bit(uint8_t slot) { return slot == 0 ? 0x08u : slot == 1 ? 0x10u : 0x4000u; }

// R's bit taken out and given to the item's own button
constexpr uint8_t moved(uint8_t bits, uint8_t to) { return bits & kR ? uint8_t((bits & ~kR) | to) : bits; }

// R as A at the pad (the cannon, the salvage arm, the Picto Box's shutter: the game reads those off A itself). An R
// already held as the state starts does nothing until it is let go, and an R held as it ends is not seen as a new
// press of R.
struct PadR {
    bool swallow = false;  // the R now held is not passed on as R
    bool as_a = false;     // and it counts as A
    // -> bit 0: take R out, bit 1: put A in
    int step(bool mode, bool r) {
        if (!r) return swallow = as_a = was = false, was_mode = mode, 0;
        if (!was && mode) swallow = as_a = true;  // pressed in the state
        if (!mode) as_a = false;
        if (mode && was && !swallow) swallow = true;  // held into it
        was = true, was_mode = mode;
        return (swallow ? 1 : 0) | (as_a ? 2 : 0);
    }
    bool was = false, was_mode = false;
};

}  // namespace mods::aimrules

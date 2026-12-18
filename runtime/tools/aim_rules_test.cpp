// SPDX-License-Identifier: MPL-2.0
// "Use items with R" (mods/aim_rules.h): the per-item rules, without the game.
#include "../src/mods/aim_rules.h"
#include <cstdio>
#include <initializer_list>

using namespace mods::aimrules;
static int failed = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); failed++; } } while (0)

int main() {
    // what R uses, and its word
    for (uint16_t i : {kBow, kBowFireIce, kBowLight, kHookshot}) CHECK(usable(i) && word(i) == Word::fire);
    for (uint16_t i : {kBoomerang, kGrapplingHook}) CHECK(usable(i) && word(i) == Word::thrown);
    for (uint16_t i : {kSkullHammer, kDekuLeaf, kEmptyBottle}) CHECK(usable(i) && word(i) == Word::swing);
    for (uint16_t i : {kTelescope, kPictoBox, kDeluxePictoBox}) CHECK(usable(i) && word(i) == Word::none);
    CHECK(word(kBombs) == Word::thrown && !usable(kBombs));  // (a held bomb is an actor, not the item in hand)
    // one word per action: A's same word is hidden where R says it
    CHECK(same_action(Word::fire) == 0x3F && same_action(Word::thrown) == 0x0E && same_action(Word::salvage) == 0x40);
    CHECK(same_action(Word::let_go) == 0x16 && same_action(Word::swing) == 0 && same_action(Word::none) == 0);
    // R stays its own button: nothing, an enemy's weapon, the leaf in flight (its own rule), the sword, Iron Boots,
    // Magic Armor, the Wind Waker, full bottles, bait, pear, letters
    for (uint16_t i : {0x100, 0x101, 0x102, 0x103, 0x29, 0x2A, 0x22, 0x51, 0x52, 0x57, 0x59, 0x82, 0x83, 0x98, 0xFF}) CHECK(!usable(i));

    // the item's button
    const uint8_t sel[5] = {kBow, kHookshot, 0x29, kBoomerang, 0x78};
    CHECK(slot_of(kBow, 0, sel) == 0);
    CHECK(slot_of(kHookshot, 0, sel) == 1);   // the ready button holds something else
    CHECK(slot_of(kBoomerang, 2, sel) == 3);  // on the d-pad
    CHECK(slot_of(kTelescope, 1, sel) == 1);  // on no button any more: the ready one
    const uint8_t twice[5] = {kEmptyBottle, kEmptyBottle, kEmptyBottle, 0xFF, 0xFF};
    CHECK(slot_of(kEmptyBottle, 1, twice) == 1);  // two bottles: the one brought out

    // R's press moves, everything else stays (ZR above all)
    CHECK(moved(kR | kZR, slot_bit(1)) == (kY | kZR));
    CHECK(moved(kR, slot_bit(3)) == kFourth);
    CHECK(moved(kR, slot_bit(2)) == kR);
    CHECK(moved(kZR | kB | kA, slot_bit(0)) == (kZR | kB | kA));
    CHECK(release_bit(0) == 8 && release_bit(1) == 0x10 && release_bit(2) == 0x4000 && release_bit(3) == 0x4000);

    // the aim states and the rope are apart
    for (uint32_t p = 0; p < 0x100; p++) CHECK(!(aim_on_foot(p) && (on_rope(p) || aim_on_boat(p))));
    // defending is neither (round 3), and plain crouching is not defending
    CHECK(defending(0x0C) && defending(0x0D) && !defending(0x0E) && !defending(0x04));
    for (uint32_t p = 0; p < 0x100; p++) CHECK(!(defending(p) && (aim_on_foot(p) || on_rope(p) || aim_on_boat(p))));

    PadR r;
    CHECK(r.step(false, true) == 0);  // R in play: untouched
    CHECK(r.step(false, false) == 0);
    CHECK(r.step(true, false) == 0);
    CHECK(r.step(true, true) == 3);   // pressed in the state: A, not R
    CHECK(r.step(true, true) == 3);
    CHECK(r.step(false, true) == 1);  // the state ended with R held: neither
    CHECK(r.step(false, false) == 0);
    CHECK(r.step(false, true) == 0);  // a new press: R again
    CHECK(r.step(true, true) == 1);   // held into the state: no shot
    CHECK(r.step(true, false) == 0);
    CHECK(r.step(true, true) == 3);
    std::printf(failed ? "%d failed\n" : "aim rules: ok\n", failed);
    return failed != 0;
}

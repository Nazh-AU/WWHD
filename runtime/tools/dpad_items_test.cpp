// D-pad items (mods/dpad_items.h): the save's key lookup, the keys' text form, the one-button rule with its swaps,
// the press on foot, and the Items screen's L + direction. No game files.
#include "mods/dpad_items.h"
#include "mods/dpad_art.h"

#include <cassert>
#include <cstdio>
#include <cstring>

using namespace mods::dpad;

namespace {
struct Mem {
    uint8_t b[0x200];
    Mem() { std::memset(b, 0xFF, sizeof b); }
    uint8_t u8(uint32_t a) const { return b[a]; }
};

void test_keys() {
    // inventory 0..0x14, spoils 0x18.., bait 0x24.., delivery 0x30..; the gaps hold nothing
    assert(key_offset(0) == 0x3C && key_offset(0x14) == 0x50);
    assert(key_offset(0x15) < 0 && key_offset(0x17) < 0);
    assert(key_offset(0x18) == 0x76 && key_offset(0x1F) == 0x7D);
    assert(key_offset(0x20) < 0 && key_offset(0x23) < 0);
    assert(key_offset(0x24) == 0x7E && key_offset(0x2B) == 0x85);
    assert(key_offset(0x30) == 0x86 && key_offset(0x37) == 0x8D);
    assert(key_offset(0x38) < 0 && key_offset(kNone) < 0);
    Mem m;
    m.b[0x3C + 3] = 0x25;  // the grappling hook in slot 3
    m.b[0x7E] = 0x82;      // bait in the bait bag's first place
    assert(item_of_key(m, 0, 3) == 0x25);
    assert(item_of_key(m, 0, 0x24) == 0x82);
    assert(item_of_key(m, 0, 4) == kNone);
    assert(item_of_key(m, 0, 0x16) == kNone);
}

void test_text() {
    Keys s;
    s.k[0] = 0x0C, s.k[2] = 0x24;
    assert(format(s) == "0C,FF,24");
    Keys t;
    assert(parse("0C,FF,24", t) && t == s);
    assert(!parse("", t) && t == Keys{});
    assert(!parse("0C,FF", t));
    assert(!parse("0C,FF,24,", t));
    assert(parse("16,05,40", t) && t.k[0] == kNone && t.k[1] == 5 && t.k[2] == kNone);  // no slot holds 16 or 40
}

void test_assign() {
    const uint8_t xyr[3] = {1, 2, 3};
    Keys s;
    Swap w = assign(s, 0, 7, xyr);
    assert(s.k[0] == 7 && w.button < 0);
    // the same key on another direction: that one is left empty (Round 7)
    w = assign(s, 1, 9, xyr);
    w = assign(s, 1, 7, xyr);
    assert(s.k[1] == 7 && s.k[0] == kNone && w.button < 0);
    // a key on Y: Y is left empty
    w = assign(s, 2, 2, xyr);
    assert(s.k[2] == 2 && w.button == 1 && w.key_for_button == kNone);
    // and with an old key on the direction: R is left empty all the same (the old key goes off the d-pad)
    w = assign(s, 2, 3, xyr);
    assert(s.k[2] == 3 && w.button == 2 && w.key_for_button == kNone);
    // the same key again: nothing
    w = assign(s, 2, 3, xyr);
    assert(s.k[2] == 3 && w.button < 0);
    // none (or a key no slot holds) clears it
    w = assign(s, 2, kNone, xyr);
    assert(s.k[2] == kNone && w.button < 0);
    s.k[2] = 5;
    assign(s, 2, 0x16, xyr);
    assert(s.k[2] == kNone);
    // a bad direction does nothing
    const Keys before = s;
    assign(s, 3, 4, xyr);
    assign(s, -1, 4, xyr);
    assert(s == before);
}

void test_fire() {
    const uint8_t items[kDirs] = {0x27, kNone, 0x31};  // bow, nothing, bombs
    Step in;
    in.pressed = kLeft;
    assert(fire(in, items) == -1);  // not eligible
    in.eligible = true;
    assert(fire(in, items) == -1);  // the game doesn't take its fourth button now
    in.fourth_ok = true;
    assert(fire(in, items) == 0);
    in.pressed = kRight;
    assert(fire(in, items) == -1);  // nothing on right
    in.pressed = kRight | kDown;
    assert(fire(in, items) == 2);
    in.pressed = kUp;
    assert(fire(in, items) == -1);  // up is the game's
    in.pressed = kDown;
    in.blocked = kDown;             // hd-minimap has down
    assert(fire(in, items) == -1);
    in.pressed = kLeft | kDown;
    assert(fire(in, items) == 0);
}

void test_menu() {
    Menu m;
    // not the Items screen: nothing changes
    uint32_t b = kL | kLeft;
    assert(m.filter(b, false) == -1 && b == (kL | kLeft));
    m.reset();
    // L down: held back; then left: an assignment, X for two reads, the cursor stays
    b = kL;
    assert(m.filter(b, true) == -1 && b == 0);
    b = kL | kLeft;
    assert(m.filter(b, true) == 0 && b == kX);
    b = kL | kLeft;
    assert(m.filter(b, true) == -1 && b == kX);  // held: no second assignment
    b = kL | kLeft;
    assert(m.filter(b, true) == -1 && b == 0);
    // down while L is still held: another assignment
    b = kL | kDown;
    assert(m.filter(b, true) == 2 && b == kX);
    // L let go after an assignment: L never reaches the game
    b = 0;
    m.filter(b, true);
    assert(!(b & kL));
    b = 0;
    m.filter(b, true);
    assert(!(b & kL));
    // L tapped alone: a short L press on release
    b = kL;
    m.filter(b, true);
    assert(b == 0);
    b = 0;
    m.filter(b, true);
    assert(b == kL);
    b = 0;
    m.filter(b, true);
    assert(b == kL);
    b = 0;
    m.filter(b, true);
    assert(b == 0);
    // a direction without L moves the cursor as before; up with L is not ours
    b = kRight;
    assert(m.filter(b, true) == -1 && b == kRight);
    b = 0;
    m.filter(b, true);
    b = kL;
    m.filter(b, true);
    b = kL | kUp;
    assert(m.filter(b, true) == -1 && b == kUp);
    // leaving the screen with L down: L goes through from then on
    b = kL;
    assert(m.filter(b, false) == -1 && b == kL);
    b = 0;
    assert(m.filter(b, true) == -1 && b == 0);
}
}  // namespace

// the port's own d-pad picture: four round buttons, clear between them and in the corners, marks where meant
void test_art() {
    constexpr int n = 64;
    auto px = [&](const std::vector<uint8_t>& v, float x, float y, int ch) { return v[(size_t(y * n) * n + size_t(x * n)) * 4 + ch]; };
    const auto hud = dpad_art::draw(n, dpad_art::Look::kHud);
    assert(hud.size() == size_t(n) * n * 4);
    assert(px(hud, 0.02f, 0.02f, 3) == 0 && px(hud, 0.97f, 0.97f, 3) == 0);  // the corners
    assert(px(hud, 0.5f, 0.5f, 3) < 128);                                     // between the buttons
    for (float c : {0.2f, 0.8f}) assert(px(hud, c, 0.5f, 3) == 255 && px(hud, 0.5f, c, 3) == 255);  // the buttons' centres
    assert(px(hud, 0.5f, 0.2f, 0) < 160);                                     // up's mark (dark) in the HUD look
    assert(px(hud, 0.5f, 0.12f, 0) > 200);                                    // the button around it (light)
    const auto dark = dpad_art::draw(n, dpad_art::Look::kHudDark);
    assert(px(dark, 0.5f, 0.2f, 0) < 60);                                     // up's mark (dark grey) on the dark set
    assert(px(dark, 0.5f, 0.27f, 0) > 60 && px(dark, 0.5f, 0.27f, 3) == 255); // the grey button round it
    assert(px(dark, 0.5f, 0.36f, 0) > 90);                                    // its light ring
    const auto left = dpad_art::draw(n, dpad_art::Look::kLabel, dpad_art::kLeft);
    assert(px(left, 0.2f, 0.5f, 0) < 100 && px(left, 0.2f, 0.5f, 3) == 255);  // the box's own direction: a dark arrow
    assert(px(left, 0.3f, 0.5f, 0) > 100);                                    // on a light grey button
    assert(px(left, 0.8f, 0.5f, 3) == 255);                                   // the others solid
    assert(px(left, 0.8f, 0.5f, 0) > 100 && px(left, 0.8f, 0.5f, 0) < 160);  // grey, no mark
}

int main() {
    test_art();
    test_keys();
    test_text();
    test_assign();
    test_fire();
    test_menu();
    std::puts("dpad_items_test: all passed");
    return 0;
}

// (this fork) The gameplay mods' HUDs on the Switch: the run/swim boost's ring (mods.cpp move_hud: "Sprint after a
// roll", the boost buttons) and the climb mod's stamina wheel (climb.cpp). The Metal and Vulkan renderers draw them
// into the TV image (mods/mod_hud.mm, gfx/vulkan/present.cpp draw_mod_overlay); the deko3d renderer had no such
// pass, so on the Switch neither showed. Here they are a frame layer of the overlay (Dear ImGui, drawn over the game
// while the settings menu is closed), only on frames where one of them is visible: the same places (fractions of the
// picture), sizes and colours as the shaders, the same fade (the mods' own and hud_gate.cpp's for the game's menus,
// events and messages).
#include "mod_hud_switch.h"

#include <algorithm>
#include <cmath>

#include "imgui.h"
#include "../mods/climb.h"
#include "../mods/mods.h"
#include "../runtime.h"

namespace mod_hud {
namespace {
constexpr float kPi = 3.14159265358979f;
struct Rgb {
    float r, g, b;
};
Rgb mix(Rgb a, Rgb b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
ImU32 colour(Rgb c, float alpha) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, std::clamp(alpha, 0.f, 1.f)));
}

// a ring as the shaders draw it: a dark outline (radius 0.50..1.0 of `rad`, 45%), the fill band 0.58..0.92: the
// part from the top clockwise to `stamina` in `full` (95%), the rest in `empty` (45%)
void ring(ImDrawList* dl, ImVec2 c, float rad, float stamina, Rgb full, Rgb empty, float alpha) {
    const float mid = rad * 0.75f, start = -kPi / 2;
    const float end = start + 2 * kPi * std::clamp(stamina, 0.f, 1.f);
    const int seg = 64;
    dl->PathArcTo(c, mid, 0, 2 * kPi, seg);
    dl->PathStroke(colour({0, 0, 0}, 0.45f * alpha), rad * 0.5f, ImDrawFlags_Closed);
    if (stamina < 1.f) {
        dl->PathArcTo(c, mid, end, start + 2 * kPi, std::max(2, int(seg * (1.f - stamina))));
        dl->PathStroke(colour(empty, 0.45f * alpha), rad * 0.34f);
    }
    if (stamina > 0.f) {
        dl->PathArcTo(c, mid, start, end, std::max(2, int(seg * stamina)));
        dl->PathStroke(colour(full, 0.95f * alpha), rad * 0.34f);
    }
}

struct Shown {
    mods::ClimbHud climb;
    mods::MoveHud move;
    bool wheel, bar;
};
Shown now() {
    Shown s;
    const float shown = mods::game_ui_hud_alpha();  // the game's menus, events and messages fade them out
    s.climb = mods::climb_hud_drawn();
    s.move = mods::move_hud_drawn();
    s.climb.alpha *= shown;
    s.move.alpha *= shown;
    s.wheel = mods::climb_enabled() && s.climb.alpha > 0.f;
    s.bar = s.move.alpha > 0.f;
    return s;
}
}  // namespace

bool wanted() {
    const Shown s = now();
    static bool wheel = false, bar = false;  // logged when one appears or goes
    if (s.wheel != wheel) LOG("[hud] the climb wheel %s", s.wheel ? "shows" : "is gone");
    if (s.bar != bar) LOG("[hud] the boost ring %s", s.bar ? "shows" : "is gone");
    wheel = s.wheel, bar = s.bar;
    return s.wheel || s.bar;
}

void draw(float w, float h) {
    const Shown s = now();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (s.wheel) {  // upper right of the screen centre, where the follow camera keeps Link
        const Rgb green{0.30f, 0.90f, 0.35f}, yellow{1.0f, 0.80f, 0.15f}, red{0.95f, 0.20f, 0.15f};
        const float st = s.climb.stamina;
        const Rgb full = s.climb.exhausted ? red : st < 0.3f ? mix(red, yellow, st / 0.3f) : green;
        const Rgb empty = s.climb.exhausted ? Rgb{0.55f, 0.08f, 0.06f} : Rgb{0.10f, 0.10f, 0.10f};
        ring(dl, ImVec2(0.60f * w, 0.38f * h), 0.05f * h, st, full, empty, s.climb.alpha);
    }
    if (s.bar) {  // just under the wheel's spot: green running, blue swimming, amber recharging; red when low
        const Rgb green{0.32f, 0.88f, 0.38f}, blue{0.30f, 0.62f, 0.95f}, amber{0.95f, 0.62f, 0.18f};
        const Rgb state = s.move.exhausted ? amber : s.move.swimming ? blue : green;
        const float st = s.move.stamina;
        const Rgb full = mix(Rgb{0.95f, 0.20f, 0.15f}, state, std::min(1.f, st / 0.3f));
        const Rgb empty = s.move.exhausted ? Rgb{0.38f, 0.24f, 0.07f} : Rgb{0.10f, 0.10f, 0.10f};
        ring(dl, ImVec2(0.60f * w, 0.49f * h), 0.042f * h, st, full, empty, s.move.alpha);
    }
}
}  // namespace mod_hud

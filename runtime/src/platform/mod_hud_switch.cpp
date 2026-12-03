// (this fork) The gameplay mods' HUDs on the Switch: the run/swim boost's ring (mods.cpp move_hud: "Sprint after a
// roll", the boost buttons) and the climb mod's stamina wheel (climb.cpp). The Metal and Vulkan renderers draw them
// into the TV image (mods/mod_hud.mm, gfx/vulkan/present.cpp draw_mod_overlay); the deko3d renderer had no such
// pass, so on the Switch neither showed. Here they are a frame layer of the overlay (Dear ImGui, drawn over the game
// while the settings menu is closed), only on frames where one of them is visible: the shaders' colours, the same
// fade (the mods' own and hud_gate.cpp's for the game's menus, events and messages).
//
// Where (2026-12-03, setting "Stamina wheel position", settings.ini switchStaminaWheel):
// - beside the magic meter (the default): just past the right end of the meter as the game draws it this frame
//   (MagicBar_00's frame W_MagicBase_00, or W_MagicBase_01 for the double meter, seen in aspect.cpp's Pane::Draw
//   hook), its top on the meter's top so it never reaches the hearts above (two rows of hearts move the meter down;
//   the frame's drawn matrix follows). Before the game has drawn a meter (no magic yet), where the small one will be.
// - beside Link: the old fixed spots, upper right of the screen centre where the follow camera keeps Link.
// - above Link's head, to one side: his position projected with the drawn camera (as wwhd_screen_point).
// Two wheels at once (climbing with the boost ring still fading) sit side by side, the climb wheel first.
// The ring's outline is a closed circle without a repeated point: a path that ends where it starts made a zero-length
// segment, which ImGui's thick lines draw as a spike (the dark notch at 3 o'clock).
#include "mod_hud_switch.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>

#include "imgui.h"
#include "guest_addr.h"
#include "../aspect.h"
#include "../gfx/switch_renderer.h"
#include "../interp.h"
#include "../mods/climb.h"
#include "../mods/mods.h"
#include "../overlay/hostui.h"
#include "../runtime.h"

namespace mod_hud {
namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kWheelRadius = 0.04f, kRingRadius = 0.0336f;  // of the screen height (2026-12-03: 20% smaller)
constexpr float kGap = 0.008f;                                 // between the meter and a wheel, and two wheels
struct Rgb {
    float r, g, b;
};
Rgb mix(Rgb a, Rgb b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
ImU32 colour(Rgb c, float alpha) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, std::clamp(alpha, 0.f, 1.f)));
}

constexpr int kSegments = 64;
// a closed circle: kSegments points, the last not repeating the first (as ImDrawList::AddCircle)
void circle(ImDrawList* dl, ImVec2 c, float r, ImU32 col, float thickness) {
    dl->PathArcTo(c, r, 0, 2 * kPi * (kSegments - 1) / kSegments, kSegments - 1);
    dl->PathStroke(col, thickness, ImDrawFlags_Closed);
}

// a ring as the shaders draw it: a dark outline (radius 0.50..1.0 of `rad`, 45%), the fill band 0.58..0.92: the
// part from the top clockwise to `stamina` in `full` (95%), the rest in `empty` (45%)
void ring(ImDrawList* dl, ImVec2 c, float rad, float stamina, Rgb full, Rgb empty, float alpha) {
    const float mid = rad * 0.75f, start = -kPi / 2;
    stamina = std::clamp(stamina, 0.f, 1.f);
    const float end = start + 2 * kPi * stamina;
    circle(dl, c, mid, colour({0, 0, 0}, 0.45f * alpha), rad * 0.5f);
    if (stamina >= 1.f) {  // full: one closed band, no seam at the top
        circle(dl, c, mid, colour(full, 0.95f * alpha), rad * 0.34f);
        return;
    }
    dl->PathArcTo(c, mid, end, start + 2 * kPi, std::max(2, int(kSegments * (1.f - stamina))));
    dl->PathStroke(colour(empty, 0.45f * alpha), rad * 0.34f);
    if (stamina > 0.f) {
        dl->PathArcTo(c, mid, start, end, std::max(2, int(kSegments * stamina)));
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

// ---- the setting
std::atomic<int> g_place{-1};
const char* kPlaceNames[] = {"magic", "link", "head"};

// ---- the magic meter as last drawn: fractions of its layout (0..1 from the left / top), TV and GamePad apart
struct Meter {
    bool seen = false;
    float right = 0, top = 0, bottom = 0;
    bool double_meter = false;
};
std::mutex g_meter_mu;
Meter g_meter[2];  // [tv]
// before any meter was drawn: the small meter's frame in Main_00 (N_Default_00 -601,338; N_HeartPos_00 16,-41;
// L_MagicBar_00 -3,-3 at 0.8; W_MagicBase_00 from -10 to 200, 33 high): right end -428, top 307, bottom 281
constexpr Meter kDefaultMeter{false, (640.f - 428.f) / 1280.f, (360.f - 307.2f) / 720.f, (360.f - 280.8f) / 720.f, false};
// the meter the wheels follow: the shown screen's, else the other screen's (in single-screen play the window shows
// the "GamePad picture" while the game draws its HUD only in the TV layout), else the default
Meter followed_meter(const char** from = nullptr) {
    const int shown = gfxsw::gamepad_view() ? 0 : 1;
    std::lock_guard<std::mutex> lk(g_meter_mu);
    const char* which = "default";
    Meter m = kDefaultMeter;
    if (g_meter[shown].seen) m = g_meter[shown], which = shown ? "TV" : "GamePad";
    else if (g_meter[1 - shown].seen) m = g_meter[1 - shown], which = shown ? "GamePad" : "TV";
    if (from) *from = which;
    return m;
}

// ---- above the head: Link's place on the screen, smoothed (the camera and Link move in the game's steps)
constexpr uint32_t kGameInfo = 0x1046F0B0, kPlayer = 0x5B2C, kLinkSize = 0x8284, kPos = 0x314;
constexpr float kHeadHeight = 140.f;  // world units above his feet: just over his head
bool g_head_valid = false;
ImVec2 g_head{};

bool guest_object(uint32_t p, uint32_t size) { return (p & 3) == 0 && p >= mem::kMem2Start && p <= mem::kMem2End - size; }
bool head_on_screen(float w, float h, ImVec2& out) {
    const uint32_t link = ld32(GD(kGameInfo) + kPlayer), cam = interp::last_camera();
    if (!guest_object(link, kLinkSize) || cam < 0x10000000u || cam >= 0x50000000u) return false;
    auto v3 = [](uint32_t a, float dy = 0) { return std::array<float, 3>{float(ldf32(a)), float(ldf32(a + 4)) + dy, float(ldf32(a + 8))}; };
    const auto eye = v3(cam + 0xDC), centre = v3(cam + 0xE8), up = v3(cam + 0xF4), p = v3(link + kPos, kHeadHeight);
    const float k = aspect::layout_scale(float(ldf32(cam + 0xD4)));
    auto sub = [](const std::array<float, 3>& a, const std::array<float, 3>& b) { return std::array<float, 3>{a[0] - b[0], a[1] - b[1], a[2] - b[2]}; };
    auto dot = [](const std::array<float, 3>& a, const std::array<float, 3>& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    auto cross = [](const std::array<float, 3>& a, const std::array<float, 3>& b) {
        return std::array<float, 3>{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    };
    auto norm = [&](std::array<float, 3> a) {
        const float l = std::sqrt(dot(a, a));
        if (l > 1e-6f) a[0] /= l, a[1] /= l, a[2] /= l;
        return a;
    };
    const auto f = norm(sub(centre, eye)), r = norm(cross(f, up)), u = cross(r, f);
    const auto d = sub(p, eye);
    const float z = dot(d, f);
    if (!(k > 0) || !(z > 1)) return false;
    const float x = dot(d, r) / z * k, y = dot(d, u) / z * k;  // layout units, 720 high, centre origin, y up
    if (!std::isfinite(x) || !std::isfinite(y)) return false;
    out = ImVec2(w * 0.5f + x * h / 720.f, h * 0.5f - y * h / 720.f);
    return true;
}
}  // namespace

Place place() {
    int v = g_place.load(std::memory_order_relaxed);
    if (v < 0) {
        std::string s;
        v = kBesideMagic;
        if (hostui::get("switchStaminaWheel", s))
            for (int i = 0; i < 3; i++)
                if (s == kPlaceNames[i]) v = i;
        g_place.store(v, std::memory_order_relaxed);
    }
    return Place(v);
}
void set_place(Place p) {
    g_place.store(p, std::memory_order_relaxed);
    hostui::set("switchStaminaWheel", kPlaceNames[p]);
    LOG("[hud] stamina wheel position: %s", kPlaceNames[p]);
}

bool watching() { return g_place.load(std::memory_order_relaxed) == kBesideMagic || g_place.load(std::memory_order_relaxed) < 0; }

void magic_frame_drawn(uint32_t pane, uint32_t root, bool tv) {
    constexpr uint32_t kSize = 0x3C, kGlobal = 0x48, kName = 0x80;
    const float rw = float(ldf32(root + kSize)), rh = float(ldf32(root + kSize + 4));
    if (!(rw > 1 && rh > 1)) return;
    const float w = float(ldf32(pane + kSize)), h = float(ldf32(pane + kSize + 4));
    // its drawn matrix (3 x 4, rows): the frame's origin is its left end, centred vertically (base position 1)
    float m[8];
    for (int i = 0; i < 8; i++) m[i] = float(ldf32(pane + kGlobal + 4 * i));
    const float right_x = m[0] * w + m[3], right_y = m[4] * w + m[7];
    const float half = std::fabs(m[5]) * h * 0.5f;
    Meter now;
    now.seen = true;
    now.right = (right_x + rw * 0.5f) / rw;
    now.top = (rh * 0.5f - (right_y + half)) / rh;
    now.bottom = (rh * 0.5f - (right_y - half)) / rh;
    now.double_meter = reinterpret_cast<const char*>(mem::ptr(pane + kName))[13] == '1';
    if (!std::isfinite(now.right) || !std::isfinite(now.top) || !std::isfinite(now.bottom)) return;
    bool changed;
    {
        std::lock_guard<std::mutex> lk(g_meter_mu);
        Meter& was = g_meter[tv ? 1 : 0];
        changed = !was.seen || was.double_meter != now.double_meter || std::fabs(was.right - now.right) > 0.01f ||
                  std::fabs(was.top - now.top) > 0.01f;
        was = now;
    }
    if (changed) {
        LOG("[hud] magic meter (%s, %s): right end %.1f, top %.1f, bottom %.1f (layout %.0f x %.0f)", tv ? "TV" : "GamePad",
            now.double_meter ? "double" : "small", now.right * rw, now.top * rh, now.bottom * rh, rw, rh);
        const char* from = "";
        const Meter f = followed_meter(&from);
        LOG("[hud] the wheels follow the %s meter (the window shows the %s picture): first wheel's box from x %.0f, top "
            "%.0f on a 1920 x 1080 screen (meter right end %.0f, top %.0f, bottom %.0f)", from,
            gfxsw::gamepad_view() ? "GamePad" : "TV", f.right * 1920 + kGap * 1080, f.top * 1080, f.right * 1920,
            f.top * 1080, f.bottom * 1080);
    }
}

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
    const float rw = kWheelRadius * h, rb = kRingRadius * h, gap = kGap * h;
    // the centres: [0] the climb wheel, [1] the boost ring
    ImVec2 c[2];
    const Place p = place();
    if (p == kBesideLink) {
        c[0] = ImVec2(0.60f * w, 0.38f * h);
        c[1] = ImVec2(0.60f * w, 0.49f * h);
    } else {
        ImVec2 at;  // the left end and top of the first wheel's box
        if (p == kAboveHead) {
            ImVec2 head;
            if (head_on_screen(w, h, head)) {
                if (!g_head_valid) g_head = head;
                g_head = ImVec2(g_head.x + (head.x - g_head.x) * 0.5f, g_head.y + (head.y - g_head.y) * 0.5f);
                g_head_valid = true;
            }
            if (!g_head_valid) g_head = ImVec2(0.5f * w, 0.35f * h);
            const float r0 = s.wheel ? rw : rb;
            at = ImVec2(g_head.x + 0.5f * r0, g_head.y - 2 * r0);  // up and to his right
        } else {
            const Meter m = followed_meter();
            at = ImVec2(m.right * w + gap, m.top * h);
        }
        if (s.wheel) {
            c[0] = ImVec2(at.x + rw, at.y + rw);
            c[1] = ImVec2(at.x + 2 * rw + gap + rb, at.y + rb);
        } else {
            c[1] = ImVec2(at.x + rb, at.y + rb);
        }
    }
    if (s.wheel) {
        const Rgb green{0.30f, 0.90f, 0.35f}, yellow{1.0f, 0.80f, 0.15f}, red{0.95f, 0.20f, 0.15f};
        const float st = s.climb.stamina;
        const Rgb full = s.climb.exhausted ? red : st < 0.3f ? mix(red, yellow, st / 0.3f) : green;
        const Rgb empty = s.climb.exhausted ? Rgb{0.55f, 0.08f, 0.06f} : Rgb{0.10f, 0.10f, 0.10f};
        ring(dl, c[0], rw, st, full, empty, s.climb.alpha);
    }
    if (s.bar) {  // green running, blue swimming, amber recharging; red when low
        const Rgb green{0.32f, 0.88f, 0.38f}, blue{0.30f, 0.62f, 0.95f}, amber{0.95f, 0.62f, 0.18f};
        const Rgb state = s.move.exhausted ? amber : s.move.swimming ? blue : green;
        const float st = s.move.stamina;
        const Rgb full = mix(Rgb{0.95f, 0.20f, 0.15f}, state, std::min(1.f, st / 0.3f));
        const Rgb empty = s.move.exhausted ? Rgb{0.38f, 0.24f, 0.07f} : Rgb{0.10f, 0.10f, 0.10f};
        ring(dl, c[1], rb, st, full, empty, s.move.alpha);
    }
}
}  // namespace mod_hud

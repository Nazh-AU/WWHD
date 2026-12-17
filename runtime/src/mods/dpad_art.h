// The port's own Switch-style d-pad picture, drawn in code (no image files, no art of this or any other game):
// four round direction buttons in a diamond, each with a small triangle pointing out, in the colours of WWHD's
// HUD (sampled from the game's own pictures on the screen, 17 Dec 2026):
//   kHud:   the in-game HUD's d-pad (it replaces the game's Wii U "+" picture, CrossKeyBtn_00): near-white
//           buttons (235) with grey marks (132..143) and a soft shadow, as the game's cross.
//   kHudDark: the same for the HUD's dark buttons (the port's Dark look), drawn to land on the game's own A / B
//           buttons beside them: grey discs with a light ring and a dark grey mark (on the console the picture
//           shows about 1.83 times its values: fill 76 -> 139, rim 47 -> 86; the A button is fill 130,134,140,
//           ring up to 186,184,182, letter 89: ZeldaSW2 17 Dec, e_play2.png). The mark at 49 showed 110 (f_play_A.png,
//           round 5: fill 134,136,141, ring 162) and at 0 black (g_play.png): the picture's values show as linear
//           light, so 26 for the letter's 89 (calculated: sRGB 0.349 -> linear 0.100).
//   kLabel: the Items screen's d-pad boxes, with the weight of the game's Y / X discs: four solid light grey
//           buttons (128,132,138), the one the box stands for with a dark grey arrow (the discs' letter grey, 84),
//           the other three no mark. Round 8 (the owner: "an odd grey semicircle cutout under each button"): shaded as
//           the game's Y disc, measured on ZeldaSW2 17 Dec (n10.png, a line down its middle): 115 at its edge, 134
//           in the middle, smoothly, and a soft shadow below and right (111 over the box's 130). The old hard-edged
//           darker lower crescent is gone.
// Pure (no game memory): runtime/tools/dpad_items_test.cpp checks it on a computer.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace dpad_art {

enum class Look { kHud, kHudDark, kLabel };
enum Dir { kUp = 0, kLeft = 1, kRight = 2, kDown = 3, kNoDir = -1 };

namespace detail {
struct Rgba { float r, g, b, a; };  // premultiplied
inline void over(Rgba& d, float r, float g, float b, float a) {
    d.r = r * a + d.r * (1 - a), d.g = g * a + d.g * (1 - a), d.b = b * a + d.b * (1 - a), d.a = a + d.a * (1 - a);
}
// the four buttons' centres (unit square, y down) and the triangle's outward direction
constexpr float kCx[4] = {0.5f, 0.2f, 0.8f, 0.5f}, kCy[4] = {0.2f, 0.5f, 0.5f, 0.8f};
constexpr float kOx[4] = {0, -1, 1, 0}, kOy[4] = {-1, 0, 0, 1};
constexpr float kRadius = 0.175f;
// inside the triangle pointing (ox, oy) from (cx, cy), "size" from its centre to its tip
inline bool in_triangle(float x, float y, float cx, float cy, float ox, float oy, float size) {
    // local frame: u along the point, v across
    const float u = (x - cx) * ox + (y - cy) * oy, v = (x - cx) * -oy + (y - cy) * ox;
    if (u < -size * 0.5f || u > size) return false;
    const float half = (size - u) * 0.6667f;  // width falls to 0 at the tip
    return std::fabs(v) <= half;
}
}  // namespace detail

// size x size pixels, RGBA8, straight alpha, rows from the top. `marked`: the direction a kLabel box stands for
// (kNoDir: none; kHud ignores it).
inline std::vector<uint8_t> draw(int size, Look look, int marked = kNoDir) {
    using namespace detail;
    std::vector<uint8_t> out(size_t(size) * size * 4, 0);
    if (size <= 0) return out;
    constexpr int kSub = 4;  // 4 x 4 samples a pixel
    for (int py = 0; py < size; py++)
        for (int px = 0; px < size; px++) {
            Rgba acc{0, 0, 0, 0};
            for (int sy = 0; sy < kSub; sy++)
                for (int sx = 0; sx < kSub; sx++) {
                    const float x = (px + (sx + 0.5f) / kSub) / size, y = (py + (sy + 0.5f) / kSub) / size;
                    Rgba d{0, 0, 0, 0};
                    for (int b = 0; b < 4; b++) {
                        const float dx = x - kCx[b], dy = y - kCy[b], r = std::sqrt(dx * dx + dy * dy);
                        const bool hud = look != Look::kLabel, dark = look == Look::kHudDark, mark = hud || b == marked;
                        // the shadow: down and right, soft
                        const float sdx = dx - 0.02f, sdy = dy - 0.03f, sr = std::sqrt(sdx * sdx + sdy * sdy);
                        if (sr < kRadius + 0.01f) {
                            const float a = std::clamp((kRadius + 0.01f - sr) / 0.03f, 0.f, 1.f) * (hud ? 0.32f : 0.15f);
                            over(d, 0, 0, 0, a);
                        }
                        if (r >= kRadius) continue;
                        const float fade = 1.f;
                        const bool rim = hud && r > kRadius - (dark ? 0.03f : 0.022f);
                        const bool lower = dy > kRadius * 0.35f;  // the darker lower edge (as the game's discs)
                        float c[3];
                        if (dark) {
                            if (rim) c[0] = 102 / 255.f, c[1] = 101 / 255.f, c[2] = 99 / 255.f;
                            else {
                                const float k = lower && r > kRadius * 0.6f ? 0.9f : 1.f;
                                c[0] = 71 * k / 255.f, c[1] = 73 * k / 255.f, c[2] = 77 * k / 255.f;
                            }
                        } else if (hud) {
                            const float v = rim ? 150.f : (lower && r > kRadius * 0.6f ? 222.f : 236.f);
                            c[0] = c[1] = c[2] = v / 255.f;
                        } else {
                            // the Y disc's shading: 1 in the middle, 0.86 at the edge (115 / 134), no hard step
                            const float q = r / kRadius, k = 1.f - 0.14f * q * q * q;
                            c[0] = 134 * k / 255.f, c[1] = 138 * k / 255.f, c[2] = 143 * k / 255.f;
                        }
                        over(d, c[0], c[1], c[2], fade);
                        if (mark && in_triangle(x, y, kCx[b], kCy[b], kOx[b], kOy[b], hud ? 0.075f : 0.085f)) {
                            const float m = (dark ? 26.f : hud ? 136.f : 84.f) / 255.f;
                            over(d, m, m, m, 1.f);
                        }
                    }
                    acc.r += d.r, acc.g += d.g, acc.b += d.b, acc.a += d.a;
                }
            const float n = kSub * kSub, a = acc.a / n;
            uint8_t* p = &out[(size_t(py) * size + px) * 4];
            if (a > 0) {
                p[0] = uint8_t(std::lround(std::clamp(acc.r / n / a, 0.f, 1.f) * 255));
                p[1] = uint8_t(std::lround(std::clamp(acc.g / n / a, 0.f, 1.f) * 255));
                p[2] = uint8_t(std::lround(std::clamp(acc.b / n / a, 0.f, 1.f) * 255));
            }
            p[3] = uint8_t(std::lround(std::clamp(a, 0.f, 1.f) * 255));
        }
    return out;
}

}  // namespace dpad_art

// SPDX-License-Identifier: MPL-2.0
// Master copy kept in a separate shared library (pinned commit e2d5459d83b4). The performance overlay's box, painted on the CPU (21 Dec 2026; the final look 22 Dec
// 2026): the Simple, Detailed or Developer box of a reading from sw2_perf_readout.hpp, for any port. It paints a straight-alpha RGBA picture (bytes R,
// G, B, A; transparent where nothing is drawn), which a port lays over its picture the way it lays the FPS counter's
// (a corner picture, a menu layer or a textured quad). Text is drawn with stb_truetype
// (third_party/stb, public domain / MIT) from a TrueType font the port passes: on the console the system font, as the
// menu's. No platform calls.
//
// The layout (the owner's concept renders, 21 Dec 2026, records/perf_overlay/concepts in WWHD's records):
//   Simple:     "93 fps · Uneven" over "Limited by: graphics (GPU)"
//   Detailed:   that, with "Frame time" / "2 s / 16.7 ms target" at the right; a full-width frame-time graph; what it
//               means; the four parts in a 2 x 2 grid, each a label, its milliseconds and a thin bar against the
//               budget; the pacing tier, the console's state, the battery and temperatures, the settings that are on
//   Developer:  Detailed, then the raw counters in two columns (names, and values in tabular figures so their digits
//               line up: the console's system font has no monospace face) and the present intervals
// Light text in one colour (BoxLook::text: white, or kInkWarmYellow); colour only on the smoothness word and the bars.
// Two styles: Open (no box: the text and bars straight on the game with a light shadow, nothing behind them) and Panel
// (a dark translucent rounded box with a thin border).
//
//   sw2::perf::Box box;
//   box.setup(font, font_size);                          // once
//   ... when a reading changes (twice a second) or the graph should move:
//   float ms[512];
//   const int n = readout.recent(s.time_s, 2.0, ms, 512);  // the graph's frame times (Detailed and Developer)
//   int w, h;
//   const uint32_t* px = box.picture(s, ms, n, level, 1080, &w, &h, graph_version);   // repainted only on a change
//   int x, y;
//   box.place(corner, insets, window_w, window_h, &x, &y);  // its top-left pixel (Open's shadow reaches past the box)
//
// Painting costs CPU time on the thread that calls picture() (the PC test reports it). A port whose presenting thread has
// no room for that paints on another thread from copies of the Snapshot and the frame times (both plain data); one Box
// is used from one thread at a time.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

#include "sw2_perf_readout.hpp"

namespace sw2::perf {

constexpr int kLevelOff = 0, kLevelSimple = 1, kLevelDetailed = 2, kLevelDeveloper = 3;

struct BoxRgba {
    uint8_t r, g, b, a;
};
// the text colour's two choices (sampled from the concept renders, 22 Dec 2026)
constexpr BoxRgba kInkWhite{248, 251, 255, 255}, kInkWarmYellow{255, 224, 106, 255};

enum class BoxStyle : uint8_t { kOpen, kPanel };

// The box's look, in pixels of a 1080-line window (they scale with its height) or in font heights (em). The defaults
// are the final look chosen on 22 Dec 2026.
struct BoxLook {
    BoxStyle style = BoxStyle::kOpen;
    BoxRgba text = kInkWhite;           // every word's colour (the one "Look" value for the text)
    uint8_t label_alpha = 200;          // secondary lines: the text colour at this alpha (78%)
    BoxRgba green{0x5B, 0xD1, 0x6A, 255};  // the smoothness word and the bars only
    BoxRgba amber{0xF0, 0xB4, 0x3C, 255};
    BoxRgba red{0xF0, 0x60, 0x5A, 255};
    float text_px = 19.0f;              // the body text's size
    float heading_scale = 1.25f;        // the frame rate line's, x text_px
    float small_scale = 0.82f;          // the graph's heading and Developer's columns, x text_px
    float line_height = 1.22f;          // em: a line's height
    float line_gap = 1.0f;              // px between lines
    float padding_x = 14.0f, padding_y = 10.0f;
    float width = 24.0f;                // em: Detailed's and Developer's least width (longer lines wrap); wider when
                                        // a grid cell or a counter's name and value need it (a wider font)
    float spacing = 0.4f;               // em: the gap between the box's groups
    float graph_height = 1.6f;          // em
    float bar_height = 0.2f;            // em: the grid's bars
    float column_gap = 1.0f;            // em: between the grid's and Developer's two columns
    // Panel
    BoxRgba panel{16, 22, 32, 196};     // 77%
    BoxRgba border{255, 255, 255, 46};
    float border_px = 1.0f;
    float rounding = 7.0f;
    // Open
    // Open's light shadow under the text and bars: their shapes blurred by shadow_radius (one box blur each way),
    // offset down and to the right. (22 Dec 2026: chosen over a wider soft shadow, 8.1 ms a Detailed paint on the
    // console against 5.7, and a thin outline, 6.8)
    BoxRgba shadow{0, 0, 0, 255};       // its colour (its strength: shadow_strength)
    float shadow_strength = 1.6f;       // x the blurred text's alpha (over 1: a firmer edge, like a soft outline)
    float shadow_radius = 1.0f;         // px: its blur
    float shadow_offset = 1.0f;         // px: down and to the right
    // the strengths of the text colour used for the graph and the bars' marks
    uint8_t graph_alpha = 235, target_alpha = 120, track_alpha = 46, mark_alpha = 210, rule_alpha = 64;
    const char* separator = " \xC2\xB7 ";  // between the frame rate and the smoothness
};

class Box {
public:
    Box();
    ~Box();
    Box(const Box&) = delete;
    Box& operator=(const Box&) = delete;
    // A TrueType font (it must stay valid). False if it cannot be used: picture() then gives null.
    bool setup(const uint8_t* font, size_t size);
    void set_look(const BoxLook& look);
    const BoxLook& look() const;
    // The box of reading `s` at `level` (kLevelSimple .. kLevelDeveloper) for a window `window_h` pixels high, with the
    // graph's frame times (oldest first; Detailed and Developer; may be none). Repainted only when the reading, the level,
    // the height, the look or `graph_version` changed (a port that moves the graph more often than the readings passes
    // a new graph_version each time). Null at level 0, before the first reading or without a font. Valid until the next
    // call; its size is the picture's whole, Open's shadow included (bleed() each side).
    const uint32_t* picture(const Snapshot& s, const float* graph_ms, int graph_n, int level, int window_h, int* w, int* h,
                            uint64_t graph_version = 0);
    // The picture's alpha: straight (the default, as the FPS counter's) or premultiplied, which a port whose overlay
    // blends premultiplied (sw2_display's kOverlayPremult) takes as it is, without the paint's last pass.
    void set_premultiplied(bool on);
    // Changes whenever picture()'s pixels do.
    uint64_t version() const { return version_; }
    // The last repaint's time on this thread's clock (ns), for the port's own cost line.
    uint64_t last_paint_ns() const { return last_paint_ns_; }
    // How far the last picture reaches past the box on each side (Open's shadow; 0 for Panel), in pixels.
    int bleed() const;
    // Where the last picture goes in a window (its top-left pixel): the box itself in the corner (sw2_perf_readout.hpp
    // Corner) at the port's insets (1080-line pixels, scaled), the bleed around it.
    void place(int corner, const CornerInsets& insets, int window_w, int window_h, int* x, int* y) const;
    // The same for any w x h box without bleed.
    static void place_in(int corner, const CornerInsets& insets, int window_w, int window_h, int w, int h, int* x, int* y);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    uint64_t version_ = 0, last_paint_ns_ = 0;
};

}  // namespace sw2::perf

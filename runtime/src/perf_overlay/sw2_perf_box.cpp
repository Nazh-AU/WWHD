// SPDX-License-Identifier: MPL-2.0
// Master copy kept in a separate shared library (pinned commit e2d5459d83b4). The performance overlay's box, painted on the CPU (sw2_perf_box.hpp: the layout and the two
// styles are described there). Text is drawn with stb_truetype (third_party/stb, public domain / MIT), compiled here on
// its own (static, as in sw2_menu.cpp).
#include "sw2_perf_box.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "../third_party/stb/stb_truetype.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace sw2::perf {
namespace {

// ---- the font: glyphs drawn once per size and kept
struct Glyph {
    int w = 0, h = 0, left = 0, top = 0;
    float advance = 0;
    std::vector<uint8_t> cover;
};
struct Font {
    stbtt_fontinfo info{};
    bool ok = false;
    std::unordered_map<uint64_t, Glyph> glyphs;
    std::unordered_map<uint32_t, float> cells;  // the monospace cell (the widest digit) per size
    float scale(float px) const { return stbtt_ScaleForMappingEmToPixels(&info, px); }
    const Glyph& glyph(uint32_t code, float px) {
        const uint64_t key = (uint64_t(uint32_t(px * 8.0f)) << 32) | code;
        const auto it = glyphs.find(key);
        if (it != glyphs.end()) return it->second;
        Glyph g;
        const float s = scale(px);
        int index = stbtt_FindGlyphIndex(&info, int(code));
        if (!index && code != ' ') index = stbtt_FindGlyphIndex(&info, '?');
        int adv = 0, lsb = 0;
        stbtt_GetGlyphHMetrics(&info, index, &adv, &lsb);
        g.advance = float(adv) * s;
        unsigned char* bmp = stbtt_GetGlyphBitmap(&info, s, s, index, &g.w, &g.h, &g.left, &g.top);
        if (bmp) {
            g.cover.assign(bmp, bmp + size_t(g.w) * size_t(g.h));
            stbtt_FreeBitmap(bmp, nullptr);
        }
        return glyphs.emplace(key, std::move(g)).first->second;
    }
    float cell(float px) {
        const uint32_t key = uint32_t(px * 8.0f);
        const auto it = cells.find(key);
        if (it != cells.end()) return it->second;
        float c = 0;
        for (uint32_t d = '0'; d <= '9'; d++) c = std::max(c, glyph(d, px).advance);
        return cells.emplace(key, std::ceil(c)).first->second;
    }
    void heights(float px, float* up, float* down) const {
        int a = 0, d = 0, gap = 0;
        stbtt_GetFontVMetrics(&info, &a, &d, &gap);
        *up = float(a) * scale(px), *down = float(-d) * scale(px);
    }
};

// the next character of UTF-8 text (a wrong byte: itself)
uint32_t next_code(const char*& p) {
    const unsigned char c = static_cast<unsigned char>(*p++);
    if (c < 0x80) return c;
    int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    uint32_t code = more == 3 ? c & 0x07 : more == 2 ? c & 0x0F : more == 1 ? c & 0x1F : c;
    while (more-- > 0 && (static_cast<unsigned char>(*p) & 0xC0) == 0x80) code = (code << 6) | (static_cast<unsigned char>(*p++) & 0x3F);
    return code;
}

// how text is set: its size in pixels, drawn bold (twice, a pixel apart), and `mono`: its digits in cells of one width
// (tabular figures, so columns of numbers line up; the console's system font has no monospace face)
struct Face {
    float px = 19;
    bool bold = false, mono = false;
};

// ---- what the box holds, laid out before it is painted (positions from the content's top left, in pixels)
struct Item {
    enum Kind : uint8_t { kText, kRect, kGraph } kind = kText;
    float x = 0, y = 0, w = 0, h = 0;  // (text: h is its line's height, the text centred in it)
    BoxRgba colour{};
    Face face;
    std::string text;
};

// Painting is done premultiplied (no division per pixel), then turned into straight alpha once (to_straight).
// x * y / 255, rounded, without a division
inline uint32_t mul255(uint32_t x, uint32_t y) {
    const uint32_t t = x * y + 128;
    return (t + (t >> 8)) >> 8;
}
inline uint32_t premul(BoxRgba c, uint32_t cover) {
    const uint32_t a = mul255(c.a, cover);
    return mul255(c.r, a) | (mul255(c.g, a) << 8) | (mul255(c.b, a) << 16) | (a << 24);
}
// a premultiplied pixel `src` over the premultiplied pixel `dst`
inline uint32_t over(uint32_t src, uint32_t dst) {
    const uint32_t keep = 255 - (src >> 24);
    if (keep == 255) return dst;
    return src + (mul255(dst & 0xFF, keep) | (mul255((dst >> 8) & 0xFF, keep) << 8) | (mul255((dst >> 16) & 0xFF, keep) << 16) |
                  (mul255(dst >> 24, keep) << 24));
}
// premultiplied to straight alpha, in place (a table instead of a division; runs of one value converted once)
void to_straight(std::vector<uint32_t>& px) {
    static uint32_t recip[256];
    if (!recip[1])
        for (uint32_t a = 1; a < 256; a++) recip[a] = (255u * 65536u + a / 2) / a;
    uint32_t last_in = 0, last_out = 0;
    for (uint32_t& p : px) {
        if (p == last_in) {
            p = last_out;
            continue;
        }
        last_in = p;
        const uint32_t a = p >> 24;
        if (a == 0 || a == 255) {
            last_out = a ? p : 0;
        } else {
            auto ch = [&](uint32_t v) { return std::min(255u, (v * recip[a] + 32768) >> 16); };
            last_out = ch(p & 0xFF) | (ch((p >> 8) & 0xFF) << 8) | (ch((p >> 16) & 0xFF) << 16) | (a << 24);
        }
        p = last_out;
    }
}
BoxRgba with_alpha(BoxRgba c, uint8_t a) { return {c.r, c.g, c.b, uint8_t(mul255(c.a, a))}; }

// one pass of a box blur of radius r along rows (step 1) or columns (step w), from `in` to `out`
void box_blur(const std::vector<uint16_t>& in, std::vector<uint16_t>& out, int w, int h, int r, bool rows) {
    const int n = rows ? w : h, lines = rows ? h : w;
    const size_t step = rows ? 1 : size_t(w), line_step = rows ? size_t(w) : 1;
    const uint32_t div = uint32_t(2 * r + 1);
    for (int l = 0; l < lines; l++) {
        const uint16_t* src = in.data() + size_t(l) * line_step;
        uint16_t* dst = out.data() + size_t(l) * line_step;
        uint32_t sum = 0;
        for (int i = -r; i <= r; i++) sum += (i >= 0 && i < n) ? src[size_t(i) * step] : 0;
        for (int i = 0; i < n; i++) {
            dst[size_t(i) * step] = uint16_t(sum / div);
            const int add = i + r + 1, sub = i - r;
            if (add < n) sum += src[size_t(add) * step];
            if (sub >= 0) sum -= src[size_t(sub) * step];
        }
    }
}

}  // namespace

struct Box::Impl {
    Font font;
    BoxLook look;
    uint32_t look_gen = 1;
    bool premultiplied = false;
    // the painted picture and what it was painted from
    std::vector<uint32_t> px;
    int w = 0, h = 0, bleed = 0, box_w = 0, box_h = 0;
    uint64_t sequence = 0, graph_version = 0;
    int level = -1, window_h = 0;
    uint32_t painted_gen = 0;
    // this paint's sizes: k pixels per 1080-line pixel, the body, heading and small faces, their line heights
    float k = 1, fh = 19, gap = 1;
    Face body, head, small, mono;
    float lh = 23, hlh = 29, slh = 19;
    std::vector<Item> items;
    std::vector<uint16_t> blur_a, blur_b;  // (Open's shadow)

    float line_height(const Face& f) const { return std::ceil(look.line_height * f.px); }
    float text_w(const char* t, const Face& f) {
        float x = 0;
        const float cell = f.mono ? font.cell(f.px) : 0;
        for (const char* p = t; *p;) {
            const uint32_t c = next_code(p);
            x += f.mono && c >= '0' && c <= '9' ? cell : font.glyph(c, f.px).advance;
        }
        return x + (f.bold ? bold_offset(f) : 0);
    }
    float bold_offset(const Face& f) const { return std::max(1.0f, std::round(0.05f * f.px)); }
    // greedy wrap into lines no wider than `width`, at spaces, or at `group` (" · ") when given
    void wrap(const char* t, float width, const Face& f, std::vector<std::string>& out, const char* group = nullptr) {
        out.clear();
        std::vector<std::string> words;
        const std::string sep = group ? group : " ";
        std::string all = t;
        for (size_t at = 0; at <= all.size();) {
            const size_t next = all.find(sep, at);
            words.push_back(all.substr(at, next == std::string::npos ? std::string::npos : next - at));
            if (next == std::string::npos) break;
            at = next + sep.size();
        }
        std::string line;
        for (const std::string& word : words) {
            if (word.empty() && !group) continue;
            const std::string tried = line.empty() ? word : line + sep + word;
            if (!line.empty() && text_w(tried.c_str(), f) > width) {
                out.push_back(line);
                line = word;
            } else {
                line = tried;
            }
        }
        if (!line.empty()) out.push_back(line);
    }

    BoxRgba ink() const { return look.text; }
    BoxRgba label() const { return with_alpha(look.text, look.label_alpha); }
    BoxRgba colour(Colour c) const {
        switch (c) {
        case Colour::kGreen: return look.green;
        case Colour::kAmber: return look.amber;
        case Colour::kRed: return look.red;
        case Colour::kLabel: return label();
        default: return ink();
        }
    }

    // ---- layout: items and the content's size
    float y = 0, maxw = 0;
    // text at x on a line `lh` high starting at yy (the text centred in it)
    float text_at(float x, float yy, float line_h, const char* t, BoxRgba c, const Face& f) {
        Item it;
        it.kind = Item::kText, it.x = x, it.y = yy, it.h = line_h, it.colour = c, it.face = f, it.text = t;
        it.w = text_w(t, f);
        maxw = std::max(maxw, x + it.w);
        items.push_back(std::move(it));
        return x + text_w(t, f);
    }
    void text_right(float right, float yy, float line_h, const char* t, BoxRgba c, const Face& f) {
        text_at(right - text_w(t, f), yy, line_h, t, c, f);
    }
    void wrapped(const char* t, BoxRgba c, float width, const Face& f, float line_h, const char* group = nullptr) {
        if (!t[0]) return;
        std::vector<std::string> lines;
        wrap(t, width, f, lines, group);
        for (const std::string& l : lines) text_at(0, y, line_h, l.c_str(), c, f), y += line_h + gap;
    }
    void rect(float x, float yy, float w, float h, BoxRgba c, Item::Kind kind = Item::kRect) {
        Item it;
        it.kind = kind, it.x = x, it.y = yy, it.w = w, it.h = h, it.colour = c;
        items.push_back(std::move(it));
    }

    void lay_out(const Snapshot& s, int lvl) {
        items.clear();
        y = 0, maxw = 0;
        char line[320], head_text[64];
        const bool detailed = lvl >= kLevelDetailed, developer = lvl >= kLevelDeveloper;
        Face head_bold = head;
        head_bold.bold = true;
        Face value = body;
        value.bold = true;
        // the width: the look's, or more when a grid cell (its label, a gap, its value at its widest) or a counter's
        // name and value do not fit in half of it (the font decides: the console's is wider than a PC's)
        const float cg = look.column_gap * fh, room = 0.6f * fh;
        float cell = 0;
        if (detailed)
            for (int p = 0; p < kPartCount; p++)
                cell = std::max(cell, text_w(part_label(Part(p)), body) + room + text_w("00.0 ms", value));
        RawPair pairs[kMaxRawPairs];
        const int npairs = developer ? raw_pairs(s, pairs, kMaxRawPairs) : 0;
        for (int i = 0; i < npairs; i++) cell = std::max(cell, text_w(pairs[i].name, small) + room + text_w(pairs[i].value, mono));
        const float width = std::ceil(std::max(look.width * fh, 2 * cell + cg)), sp = look.spacing * fh;
        // the header: "93 fps · Uneven" over the verdict; Detailed: the graph's heading at the right
        fps_text(s, head_text, sizeof head_text);
        float x = text_at(0, y, hlh, head_text, ink(), head_bold);
        x = text_at(x, y, hlh, look.separator, label(), head);
        text_at(x, y, hlh, smooth_text(s.smooth), colour(smooth_colour(s.smooth)), head_bold);
        // the graph's heading at the right of the two lines, when both fit beside the words (else over the graph)
        const char* const verdict = verdict_short_text(s.verdict);
        graph_scale_text(s, line, sizeof line);
        const float beside_room = 0.8f * fh;
        const bool beside = detailed && x + text_w(smooth_text(s.smooth), head_bold) + beside_room + text_w(graph_title_text(), small) <= width &&
                            text_w(verdict, body) + beside_room + text_w(line, small) <= width;
        if (beside) text_right(width, y, hlh, graph_title_text(), label(), small);
        y += hlh + gap;
        text_at(0, y, lh, verdict, label(), body);
        if (beside) text_right(width, y, lh, line, label(), small);
        y += lh + gap;
        if (!detailed) return;
        if (!beside) {
            std::string both = std::string(graph_title_text()) + look.separator + line;
            text_right(width, y, slh, both.c_str(), label(), small);
            y += slh + gap;
        }
        maxw = std::max(maxw, width);
        // the frame-time graph, the box's full width
        y += sp * 0.5f;
        rect(0, y, width, look.graph_height * fh, ink(), Item::kGraph);
        y += look.graph_height * fh + sp;
        meaning_text(s, line, sizeof line);
        wrapped(line, ink(), width, body, lh);
        smooth_meaning_text(s, line, sizeof line);
        wrapped(line, ink(), width, body, lh);
        y += sp * 0.5f;
        // the four parts, two by two: the label, the milliseconds (bold) at the right, a thin bar under them
        const float cw = (width - cg) * 0.5f, bh = std::max(2.0f, look.bar_height * fh);
        const Part order[4] = {kGameLogic, kGameScene, kRenderSubmit, kGpu};
        for (int row = 0; row < 2; row++) {
            for (int col = 0; col < 2; col++) {
                const Part p = order[row * 2 + col];
                const float x0 = float(col) * (cw + cg), ms = s.part_ms[p];
                text_at(x0, y, lh, part_label(p), ink(), body);
                if (ms >= 0) snprintf(line, sizeof line, "%.1f ms", double(ms));
                else snprintf(line, sizeof line, "? ms");
                text_right(x0 + cw, y, lh, line, ms >= 0 ? ink() : label(), value);
                const float top = y + lh + 0.12f * fh;
                rect(x0, top, cw, bh, with_alpha(ink(), look.track_alpha));
                const float f = ms >= 0 ? bar_fraction(ms, s.budget_ms) : 0;
                if (f > 0) rect(x0, top, cw * f, bh, colour(load_colour(s.part_load[p])));
                const float mark_w = std::max(1.0f, std::round(1.5f * k));
                rect(x0 + cw / kBarSpan - mark_w * 0.5f, top - 2 * k, mark_w, bh + 4 * k, with_alpha(ink(), look.mark_alpha));
            }
            y += lh + 0.12f * fh + bh + 0.5f * fh;
        }
        y += sp * 0.25f;
        tier_text(s, line, sizeof line);
        wrapped(line, ink(), width, body, lh);
        state_text(s, line, sizeof line);
        wrapped(line, label(), width, body, lh, " \xC2\xB7 ");
        power_text(s, line, sizeof line);
        wrapped(line, label(), width, body, lh, " \xC2\xB7 ");
        flags_text(s, line, sizeof line);
        wrapped(line, label(), width, body, lh, " \xC2\xB7 ");
        if (!developer) return;
        // the raw counters: a rule, then name and value pairs in two monospace columns, the present intervals under them
        y += sp * 0.5f;
        rect(0, y, width, std::max(1.0f, std::round(k)), with_alpha(ink(), look.rule_alpha));
        y += std::max(1.0f, std::round(k)) + sp * 0.75f;
        const int n = npairs, rows = (n + 1) / 2;
        for (int r = 0; r < rows; r++) {
            for (int col = 0; col < 2; col++) {
                const int i = col * rows + r;
                if (i >= n) continue;
                const float x0 = float(col) * (cw + cg);
                text_at(x0, y, slh, pairs[i].name, label(), small);
                text_right(x0 + cw, y, slh, pairs[i].value, ink(), mono);
            }
            y += slh + gap;
        }
        raw_histogram_text(s, line, sizeof line);
        wrapped(line, label(), width, small, slh, " \xC2\xB7 ");
    }

    // ---- painting
    struct Ink {
        BoxRgba colour{};
        uint32_t src[256];   // premultiplied colour at each cover
        uint32_t keep[256];  // 255 - its alpha
    };
    std::vector<Ink> inks;  // (a few colours; rebuilt with the look)
    const Ink& ink_of(BoxRgba c) {
        for (const Ink& i : inks)
            if (i.colour.r == c.r && i.colour.g == c.g && i.colour.b == c.b && i.colour.a == c.a) return i;
        Ink i;
        i.colour = c;
        for (uint32_t cv = 0; cv < 256; cv++) i.src[cv] = premul(c, cv), i.keep[cv] = 255 - (i.src[cv] >> 24);
        inks.push_back(i);
        return inks.back();
    }
    void fill(float fx, float fy, float fw, float fh_, BoxRgba c) {
        const int x0 = std::max(0, int(std::lround(fx))), y0 = std::max(0, int(std::lround(fy)));
        const int x1 = std::min(w, int(std::lround(fx + fw))), y1 = std::min(h, int(std::lround(fy + fh_)));
        const uint32_t src = premul(c, 255);
        for (int yy = y0; yy < y1; yy++) {
            uint32_t* row = px.data() + size_t(yy) * size_t(w);
            for (int xx = x0; xx < x1; xx++) row[xx] = over(src, row[xx]);
        }
    }
    void glyph_at(const Glyph& g, int gx, int gy, const Ink& ink) {
        const int q0 = std::max(0, -gx), q1 = std::min(g.w, w - gx);
        for (int r = 0; r < g.h; r++) {
            const int yy = gy + r;
            if (yy < 0 || yy >= h) continue;
            uint32_t* row = px.data() + size_t(yy) * size_t(w) + gx;
            const uint8_t* cov = g.cover.data() + size_t(r) * size_t(g.w);
            for (int q = q0; q < q1; q++) {
                const uint32_t cv = cov[q];
                if (!cv) continue;
                const uint32_t d = row[q], keep = ink.keep[cv];
                row[q] = ink.src[cv] + (mul255(d & 0xFF, keep) | (mul255((d >> 8) & 0xFF, keep) << 8) |
                                        (mul255((d >> 16) & 0xFF, keep) << 16) | (mul255(d >> 24, keep) << 24));
            }
        }
    }
    void text(const Item& it, float ox, float oy) {
        const Face& f = it.face;
        float up = 0, down = 0;
        font.heights(f.px, &up, &down);
        const int base = int(std::lround(oy + it.y + (it.h - (up + down)) * 0.5f + up));
        const Ink& ink = ink_of(it.colour);
        const float cell = f.mono ? font.cell(f.px) : 0, bo = f.bold ? bold_offset(f) : 0;
        float pen = ox + it.x;
        for (const char* p = it.text.c_str(); *p;) {
            const uint32_t c = next_code(p);
            const Glyph& g = font.glyph(c, f.px);
            const bool in_cell = f.mono && c >= '0' && c <= '9';
            const float at = in_cell ? pen + std::floor((cell - g.advance) * 0.5f) : pen;
            const int gx = int(std::lround(at)) + g.left, gy = base + g.top;
            glyph_at(g, gx, gy, ink);
            if (bo > 0) glyph_at(g, gx + int(bo), gy, ink);
            pen += in_cell ? cell : g.advance;
        }
    }
    // the graph: the target line (dashed) and each frame time a point, joined
    void graph(const Item& it, const Snapshot& s, const float* ms, int n, float ox, float oy) {
        const float target = graph_target_ms(s);
        const float top = std::min(100.0f, std::max({2.2f * target, 1.3f * s.normal_ms, 1.0f}));
        auto yof = [&](float v) { return oy + it.y + it.h - it.h * std::min(std::max(v, 0.0f), top) / top; };
        const float t = std::max(1.0f, std::round(k));
        if (target > 0) {
            const float ty = std::round(yof(target)), dash = 5 * k, space = 4 * k;
            for (float x = 0; x < it.w; x += dash + space)
                fill(ox + it.x + x, ty, std::min(dash, it.w - x), t, with_alpha(it.colour, look.target_alpha));
        }
        if (n < 2 || !ms) return;
        const BoxRgba line = with_alpha(it.colour, look.graph_alpha);
        float px0 = ox + it.x, py0 = yof(ms[0]);
        for (int i = 1; i < n; i++) {
            const float px1 = ox + it.x + it.w * float(i) / float(n - 1), py1 = yof(ms[i]);
            const int steps = std::max(1, int(std::ceil(std::max(std::fabs(px1 - px0), std::fabs(py1 - py0)))));
            for (int j = 0; j < steps; j++) {
                const float f = float(j) / float(steps);
                plot(px0 + (px1 - px0) * f, py0 + (py1 - py0) * f, t, line);
            }
            px0 = px1, py0 = py1;
        }
    }
    // a t x t dot that does not darken where the line has already drawn (the line stays even where it doubles back)
    void plot(float fx, float fy, float t, BoxRgba c) {
        const int x0 = std::max(0, int(std::lround(fx))), y0 = std::max(0, int(std::lround(fy)));
        const int x1 = std::min(w, x0 + int(t)), y1 = std::min(h, y0 + int(t));
        const uint32_t src = premul(c, 255);
        for (int yy = y0; yy < y1; yy++)
            for (int xx = x0; xx < x1; xx++) {
                uint32_t& p = px[size_t(yy) * size_t(w) + size_t(xx)];
                if ((p >> 24) < (src >> 24)) p = over(src, p);
            }
    }
    // the coverage (0..255) of a rounded rectangle at a pixel's centre
    static uint32_t rounded_cover(float cx, float cy, float x0, float y0, float x1, float y1, float r) {
        if (cx < x0 - 0.5f || cx > x1 + 0.5f || cy < y0 - 0.5f || cy > y1 + 0.5f) return 0;
        const float dx = cx < x0 + r ? x0 + r - cx : cx > x1 - r ? cx - (x1 - r) : 0;
        const float dy = cy < y0 + r ? y0 + r - cy : cy > y1 - r ? cy - (y1 - r) : 0;
        float d;
        if (dx > 0 && dy > 0) d = std::sqrt(dx * dx + dy * dy) - r;
        else d = std::max(std::max(x0 - cx, cx - x1), std::max(y0 - cy, cy - y1));
        return d >= 0.5f ? 0 : d <= -0.5f ? 255 : uint32_t((0.5f - d) * 255.0f);
    }
    void panel() {
        const float r = look.rounding * k, b = std::max(1.0f, std::round(look.border_px * k));
        const float x0 = float(bleed), y0 = float(bleed), x1 = float(bleed + box_w), y1 = float(bleed + box_h);
        const uint32_t inner_rgba = premul(look.panel, 255);
        for (int yy = 0; yy < h; yy++) {
            uint32_t* row = px.data() + size_t(yy) * size_t(w);
            const bool middle = yy > y0 + r + b + 1 && yy < y1 - r - b - 1;
            for (int xx = 0; xx < w; xx++) {
                const float cx = xx + 0.5f, cy = yy + 0.5f;
                if (middle && cx > x0 + b + 1 && cx < x1 - b - 1) {
                    row[xx] = inner_rgba;
                    continue;
                }
                const uint32_t outer = rounded_cover(cx, cy, x0, y0, x1, y1, r);
                if (!outer) continue;
                const uint32_t inner = rounded_cover(cx, cy, x0 + b, y0 + b, x1 - b, y1 - b, std::max(0.0f, r - b));
                // the border where the outer shape is and the inner is not; the panel inside
                const uint32_t p = premul(look.panel, inner), e = premul(look.border, outer > inner ? outer - inner : 0);
                row[xx] = over(e, p);
            }
        }
    }
    // Open: the text's soft shadow (its alpha blurred, moved and made firmer), under the text
    void open_under() {
        const size_t n = size_t(w) * size_t(h);
        blur_a.resize(n), blur_b.resize(n);
        for (size_t i = 0; i < n; i++) blur_a[i] = uint16_t(px[i] >> 24);
        const int o = int(std::lround(look.shadow_offset * k));
        const float strength = look.shadow_strength * float(look.shadow.a) / 255.0f;
        const int r = std::max(1, int(std::lround(look.shadow_radius * k)));
        box_blur(blur_a, blur_b, w, h, r, true);
        box_blur(blur_b, blur_a, w, h, r, false);
        // the shadow's colour at each strength, worked out once (premultiplied)
        uint32_t shade[256];
        for (uint32_t v = 0; v < 256; v++)
            shade[v] = premul({look.shadow.r, look.shadow.g, look.shadow.b, 255}, uint32_t(std::min(255.0f, float(v) * strength)));
        for (int yy = std::max(0, o); yy < h; yy++) {
            uint32_t* row = px.data() + size_t(yy) * size_t(w);
            const uint16_t* edge_row = blur_a.data() + size_t(yy - o) * size_t(w);
            for (int xx = std::max(0, o); xx < w; xx++) {
                const uint32_t v = edge_row[xx - o];
                if (!v) continue;
                // the edge, the text over it
                row[xx] = over(row[xx], shade[std::min(v, 255u)]);
            }
        }
    }
    int edge_reach() const { return int(std::ceil((look.shadow_radius + look.shadow_offset) * k)) + 1; }
    void paint(const Snapshot& s, const float* ms, int n) {
        const float padx = look.padding_x * k, pady = look.padding_y * k;
        box_w = int(std::ceil(maxw + 2 * padx)), box_h = int(std::ceil(y - gap + 2 * pady));
        const bool open = look.style == BoxStyle::kOpen;
        bleed = !open ? 0 : edge_reach();
        w = box_w + 2 * bleed, h = box_h + 2 * bleed;
        px.assign(size_t(w) * size_t(h), 0);
        if (!open) panel();
        const float ox = float(bleed) + padx, oy = float(bleed) + pady;
        for (const Item& it : items) {
            switch (it.kind) {
            case Item::kText: text(it, ox, oy); break;
            case Item::kRect: fill(ox + it.x, oy + it.y, it.w, it.h, it.colour); break;
            case Item::kGraph: graph(it, s, ms, n, ox, oy); break;
            }
        }
        if (open) open_under();
        if (!premultiplied) to_straight(px);
    }
};

Box::Box() : impl_(new Impl) {}
Box::~Box() = default;

bool Box::setup(const uint8_t* font, size_t size) {
    Impl& m = *impl_;
    m.font.ok = font && size && stbtt_InitFont(&m.font.info, font, stbtt_GetFontOffsetForIndex(font, 0)) != 0;
    m.font.glyphs.clear();
    m.font.cells.clear();
    m.painted_gen = 0;
    return m.font.ok;
}

void Box::set_look(const BoxLook& look) {
    impl_->look = look;
    impl_->inks.clear();
    impl_->look_gen++;
}

const BoxLook& Box::look() const { return impl_->look; }

void Box::set_premultiplied(bool on) {
    if (impl_->premultiplied == on) return;
    impl_->premultiplied = on;
    impl_->look_gen++;  // (repainted in the new form)
}

int Box::bleed() const { return impl_->bleed; }

const uint32_t* Box::picture(const Snapshot& s, const float* graph_ms, int graph_n, int level, int window_h, int* w, int* h,
                             uint64_t graph_version) {
    Impl& m = *impl_;
    *w = *h = 0;
    if (!m.font.ok || level <= kLevelOff || s.sequence == 0 || window_h <= 0) return nullptr;
    level = std::min(level, kLevelDeveloper);
    if (m.painted_gen != m.look_gen || m.sequence != s.sequence || m.level != level || m.window_h != window_h ||
        m.graph_version != graph_version) {
        const auto t0 = std::chrono::steady_clock::now();
        m.k = float(window_h) / 1080.0f;
        m.fh = m.look.text_px * m.k;
        m.body = {m.fh, false, false};
        m.head = {m.fh * m.look.heading_scale, false, false};
        m.small = {m.fh * m.look.small_scale, false, false};
        m.mono = {m.fh * m.look.small_scale, false, true};
        m.lh = m.line_height(m.body), m.hlh = m.line_height(m.head), m.slh = m.line_height(m.small);
        m.gap = m.look.line_gap * m.k;
        m.lay_out(s, level);
        m.paint(s, graph_ms, level >= kLevelDetailed ? graph_n : 0);
        m.sequence = s.sequence, m.level = level, m.window_h = window_h, m.painted_gen = m.look_gen;
        m.graph_version = graph_version;
        version_++;
        last_paint_ns_ = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    }
    *w = m.w, *h = m.h;
    return m.px.data();
}

void Box::place(int corner, const CornerInsets& insets, int window_w, int window_h, int* x, int* y) const {
    const Impl& m = *impl_;
    place_in(corner, insets, window_w, window_h, m.box_w, m.box_h, x, y);
    *x -= m.bleed, *y -= m.bleed;
}

void Box::place_in(int corner, const CornerInsets& insets, int window_w, int window_h, int w, int h, int* x, int* y) {
    const Place p = sw2::perf::place(corner, insets, float(window_w), float(window_h));
    *x = int(std::lround(p.x - p.pivot_x * float(w)));
    *y = int(std::lround(p.y - p.pivot_y * float(h)));
}

}  // namespace sw2::perf

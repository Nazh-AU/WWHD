// SPDX-License-Identifier: MPL-2.0
// (this fork, 2026-12-17) A BFFNT font's character advances, read from the player's own game file (the message font
// CKingMsg.bffnt, game_layouts::file): for laying out texts the port changes (dpad_wording.h) with the widths the
// game draws them at. Nothing of the font is stored in the port. Pure (dpad_wording_test checks it on a made-up font).
//
// The file: a header (magic FFNT or CFNT, its byte-order mark at +4, its size at +6), then blocks, each a 4-byte magic
// and a 32-bit size: FINF (+0x18 the first CWDH's data, +0x1C the first CMAP's data: pointers 8 bytes after a block's
// magic), CWDH (first and last glyph index, the next CWDH's data, then per glyph left, glyph width, advance: 3 bytes),
// CMAP (first and last code, method, the next CMAP's data; method 0 a run, 1 a table, 2 pairs of code and glyph).
#pragma once
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace mods::font_widths {

struct Widths {
    std::unordered_map<char16_t, uint8_t> advance;  // a character's advance (font units)
    int fallback = 0;                                // a character the font lacks: its most common advance
    int of(char16_t u) const {
        const auto it = advance.find(u);
        return it != advance.end() ? it->second : fallback;
    }
};

// false if the data is not a font with widths
inline bool parse(const uint8_t* d, size_t n, Widths& out) {
    if (n < 0x14 || (std::memcmp(d, "FFNT", 4) && std::memcmp(d, "CFNT", 4))) return false;
    const bool little = d[4] == 0xFF && d[5] == 0xFE;
    auto ok = [&](size_t at, size_t len) { return at <= n && len <= n - at; };
    auto u16 = [&](size_t at) -> uint32_t { return little ? d[at] | d[at + 1] << 8 : d[at] << 8 | d[at + 1]; };
    auto u32 = [&](size_t at) -> uint32_t {
        return little ? uint32_t(d[at]) | d[at + 1] << 8 | d[at + 2] << 16 | uint32_t(d[at + 3]) << 24
                      : uint32_t(d[at]) << 24 | d[at + 1] << 16 | d[at + 2] << 8 | d[at + 3];
    };
    const size_t finf = u16(6);
    if (!ok(finf, 0x20) || std::memcmp(d + finf, "FINF", 4)) return false;
    std::unordered_map<uint32_t, uint8_t> glyph;  // glyph index -> advance
    size_t cwdh = u32(finf + 0x18);
    for (int guard = 0; cwdh >= 8 && guard < 4096; guard++) {
        const size_t b = cwdh - 8;
        if (!ok(b, 16) || std::memcmp(d + b, "CWDH", 4)) return false;
        const uint32_t first = u16(b + 8), last = u16(b + 10);
        for (uint32_t g = first; g <= last && ok(b + 16 + (g - first) * 3, 3); g++) glyph[g] = d[b + 16 + (g - first) * 3 + 2];
        cwdh = u32(b + 12);
    }
    auto add = [&](uint32_t code, uint32_t g) {
        if (const auto it = glyph.find(g); it != glyph.end() && code <= 0xFFFF) out.advance[char16_t(code)] = it->second;
    };
    size_t cmap = u32(finf + 0x1C);
    for (int guard = 0; cmap >= 8 && guard < 4096; guard++) {
        const size_t b = cmap - 8;
        if (!ok(b, 20) || std::memcmp(d + b, "CMAP", 4)) return false;
        const uint32_t first = u16(b + 8), last = u16(b + 10), method = u16(b + 12);
        const size_t p = b + 20;
        if (method == 0) {
            if (!ok(p, 2)) return false;
            for (uint32_t c = first; c <= last; c++) add(c, u16(p) + (c - first));
        } else if (method == 1) {
            for (uint32_t c = first; c <= last && ok(p + (c - first) * 2, 2); c++)
                if (u16(p + (c - first) * 2) != 0xFFFF) add(c, u16(p + (c - first) * 2));
        } else if (method == 2) {
            if (!ok(p, 2)) return false;
            const uint32_t count = u16(p);
            for (uint32_t k = 0; k < count && ok(p + 2 + k * 4, 4); k++) add(u16(p + 2 + k * 4), u16(p + 4 + k * 4));
        }
        cmap = u32(b + 16);
    }
    if (out.advance.empty()) return false;
    std::unordered_map<int, int> count;
    int best = 0;
    for (const auto& [c, w] : out.advance)
        if (++count[w] > count[best]) best = w;
    out.fallback = best;
    return true;
}

}  // namespace mods::font_widths

// SPDX-License-Identifier: MPL-2.0
// dpad_wording.h's checks. With a file argument: each line a text in port_wording's notation (UTF-8, {g.t:hex} codes,
// "\n" for a line break), printed back with the d-pad added (unchanged lines print "=").
//   g++ -std=c++20 -O1 -Iruntime/src -o dpad_wording_test runtime/tools/dpad_wording_test.cpp
#include "mods/dpad_wording.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>

using namespace mods::dpad_wording;

static std::u16string enc(const std::string& s8) {
    std::u16string out;
    const char* s = s8.c_str();
    while (*s) {
        if (s[0] == '\\' && s[1] == 'n') { out.push_back(u'\n'); s += 2; continue; }
        if (*s == '{') {
            unsigned g = 0, t = 0;
            const char* p = s + 1;
            while (*p >= '0' && *p <= '9') g = g * 10 + unsigned(*p++ - '0');
            p++;
            while (*p >= '0' && *p <= '9') t = t * 10 + unsigned(*p++ - '0');
            p++;
            std::u16string params;
            while (*p && *p != '}') {
                unsigned v = 0;
                for (int k = 0; k < 4; k++, p++) v = v * 16 + unsigned(*p <= '9' ? *p - '0' : *p - 'a' + 10);
                params.push_back(char16_t(v));
            }
            out.push_back(0x0E), out.push_back(char16_t(g)), out.push_back(char16_t(t)), out.push_back(char16_t(2 * params.size()));
            out += params;
            s = p + 1;
            continue;
        }
        const unsigned char c0 = (unsigned char)*s;
        if (c0 < 0x80) out.push_back(c0), s += 1;
        else if ((c0 & 0xE0) == 0xC0) out.push_back(char16_t((c0 & 0x1F) << 6 | (s[1] & 0x3F))), s += 2;
        else out.push_back(char16_t((c0 & 0x0F) << 12 | (s[1] & 0x3F) << 6 | (s[2] & 0x3F))), s += 3;
    }
    return out;
}
static std::string dec(const std::u16string& t) {
    std::string out;
    for (size_t i = 0; i < t.size();) {
        if (const size_t n = code_len(t, i)) {
            char b[16];
            std::snprintf(b, sizeof b, "{%u.%u:", unsigned(t[i + 1]), unsigned(t[i + 2]));
            out += b;
            for (size_t k = 4; k < n; k++) std::snprintf(b, sizeof b, "%04x", unsigned(t[i + k])), out += b;
            out += "}";
            i += n;
            continue;
        }
        const char16_t u = t[i++];
        if (u == u'\n') out += "\\n";
        else if (u < 0x80) out.push_back(char(u));
        else if (u < 0x800) out.push_back(char(0xC0 | u >> 6)), out.push_back(char(0x80 | (u & 0x3F)));
        else out.push_back(char(0xE0 | u >> 12)), out.push_back(char(0x80 | ((u >> 6) & 0x3F))), out.push_back(char(0x80 | (u & 0x3F)));
    }
    return out;
}

static int fails = 0;
static std::string words_only(const std::u16string& t) {  // the text's words and icons, one space between
    std::string out;
    for (const Line& w : words_of(split_lines(t), 0, split_lines(t).size())) out += dec(w) + " ";
    return out;
}
// the wrap's rules on a text: never more lines than before; with `font` no line of a changed paragraph wider than
// the box or the widest before (whichever is more), without it than the widest before; the words kept (with the list's
// additions) in order; `kept`: the text could not keep its lines and is returned as it was
static void wrap_ok(const char* in, int kept, const Widths* font = nullptr) {
    int n = 0, k = -1;
    const std::u16string before = enc(in), after = add_dpad(before, &n, &k, font);
    int budget = 0;
    for (const Line& l : split_lines(before)) budget = std::max(budget, line_width(l, font));
    if (font) budget = std::max(budget, kBoxUnits);
    bool ok = k == kept && split_lines(after).size() <= split_lines(before).size();
    if (kept) ok &= n == 0 && after == before;
    else ok &= n > 0 && words_only(after) == words_only(add_dpad_lists(before, nullptr));
    for (const Line& l : split_lines(after)) ok &= !has_dpad(l) || line_width(l, font) <= budget;
    std::printf("%s %s\n   -> %s (kept %d)\n", ok ? "ok  " : "FAIL", in, dec(after).c_str(), k);
    if (!ok) fails++;
}
// a made-up font for the checks: big-endian FFNT, glyphs 0 'A' (advance 20) and 1 'B' (advance 30), CMAP method 0
static void font_ok() {
    std::vector<uint8_t> f(0x14 + 0x20 + 0x16 + 0x18, 0);
    auto be16 = [&](size_t at, uint32_t v) { f[at] = uint8_t(v >> 8), f[at + 1] = uint8_t(v); };
    auto be32 = [&](size_t at, uint32_t v) { be16(at, v >> 16), be16(at + 2, v & 0xFFFF); };
    const size_t finf = 0x14, cwdh = finf + 0x20, cmap = cwdh + 0x16;
    std::memcpy(&f[0], "FFNT", 4), f[4] = 0xFE, f[5] = 0xFF, be16(6, 0x14);
    std::memcpy(&f[finf], "FINF", 4), be32(finf + 4, 0x20), be32(finf + 0x18, uint32_t(cwdh + 8)), be32(finf + 0x1C, uint32_t(cmap + 8));
    std::memcpy(&f[cwdh], "CWDH", 4), be32(cwdh + 4, 0x16), be16(cwdh + 8, 0), be16(cwdh + 10, 1), be32(cwdh + 12, 0);
    f[cwdh + 16] = 0, f[cwdh + 17] = 18, f[cwdh + 18] = 20, f[cwdh + 19] = 1, f[cwdh + 20] = 28, f[cwdh + 21] = 30;
    std::memcpy(&f[cmap], "CMAP", 4), be32(cmap + 4, 0x18), be16(cmap + 8, 'A'), be16(cmap + 10, 'B'), be16(cmap + 12, 0);
    be32(cmap + 16, 0), be16(cmap + 20, 0);
    Widths w;
    const bool ok = mods::font_widths::parse(f.data(), f.size(), w) && w.of(u'A') == 20 && w.of(u'B') == 30 && w.advance.size() == 2;
    std::printf("%s font_widths::parse on a made-up font\n", ok ? "ok  " : "FAIL");
    if (!ok) fails++;
}
static bool g_wrap = false;  // the whole pass (lists and re-wrap), else the lists alone
static void check(const char* in, const char* want, int lists) {
    int n = -1;
    const std::string got = dec(g_wrap ? add_dpad(enc(in), &n) : add_dpad_lists(enc(in), &n));
    if (got != want || n != lists) {
        std::printf("FAIL: %s\n  got  %s (%d)\n  want %s (%d)\n", in, got.c_str(), n, want, lists);
        fails++;
    }
}

int main(int argc, char** argv) {
    if (argc > 1) {
        std::ifstream f(argv[1]);
        std::string line;
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            // "id<TAB>text" or the text alone; changed texts print with the lines' widths against the budget
            std::string id;
            if (const size_t tab = line.find('\t'); tab != std::string::npos) id = line.substr(0, tab), line = line.substr(tab + 1);
            int n = 0, g = 0;
            const std::u16string in = enc(line), out = add_dpad(in, &n, &g);  // (g: kept as the game's)
            if (!n) { std::printf("=\n"); continue; }
            int budget = 0, widest = 0;
            for (const Line& l : split_lines(in)) budget = std::max(budget, line_width(l));
            for (const Line& l : split_lines(out)) widest = std::max(widest, line_width(l));
            std::printf("%s%s%s budget %d widest %d lines %zu->%zu: %s\n", id.c_str(), id.empty() ? "" : " ", g ? "KEPT" : "same",
                        budget, widest, split_lines(in).size(), split_lines(out).size(), dec(out).c_str());
        }
        return 0;
    }
    check("Set it to {3.6:}, {3.5:}, or {3.4:}.", "Set it to {3.6:}, {3.5:}, {3.4:}, or {3.34:}.", 1);
    check("{3.6:}, {0.3:0000}{3.5:}{0.3:0000}, or {0.3:0000}{3.4:}{0.3:0000} to",
          "{3.6:}, {0.3:0000}{3.5:}, {3.4:}{0.3:0000}, or {0.3:0000}{3.34:}{0.3:0000} to", 1);
    check("avec {3.6:}, {3.5:} ou {3.4:}.", "avec {3.6:}, {3.5:}, {3.4:} ou {3.34:}.", 1);
    check("con {3.6:}, {3.5:} o {3.4:}.", "con {3.6:}, {3.5:}, {3.4:} o {3.34:}.", 1);
    check("to {3.6:},\\n{3.5:}, or {3.4:}!", "to {3.6:},\\n{3.5:}, {3.4:}, or {3.34:}!", 1);
    check("to {3.6:}, {3.5:},\\nor {3.4:}!", "to {3.6:}, {3.5:}, {3.4:},\\nor {3.34:}!", 1);
    check("use with\\n{3.6:}, {3.5:}, and {3.4:}.", "use with\\n{3.6:}, {3.5:}, {3.4:}, and {3.34:}.", 1);
    check("{3.6:}, {3.5:} oder {3.4:}", "{3.6:}, {3.5:}, {3.4:} oder {3.34:}", 1);
    // not a list: one or two icons, words between the first two, a long word, the same icon twice, a longer list
    check("If you press {3.5:}, you can look", "If you press {3.5:}, you can look", 0);
    check("Press {3.0:} to snap shots ({3.3:} and {3.4:} also work)", "Press {3.0:} to snap shots ({3.3:} and {3.4:} also work)", 0);
    check("{3.6:} then {3.5:}, or {3.4:}", "{3.6:} then {3.5:}, or {3.4:}", 0);
    check("{3.6:}, {3.5:}, otherwise {3.4:}", "{3.6:}, {3.5:}, otherwise {3.4:}", 0);
    check("{3.6:}, {3.6:}, or {3.4:}", "{3.6:}, {3.6:}, or {3.4:}", 0);
    check("{3.6:}, {3.5:}, {3.4:}, or {3.34:}", "{3.6:}, {3.5:}, {3.4:}, or {3.34:}", 0);
    check("A: {3.6:}, {3.5:}, or {3.4:}. B: {3.6:}, {3.5:} or {3.4:}.",
          "A: {3.6:}, {3.5:}, {3.4:}, or {3.34:}. B: {3.6:}, {3.5:}, {3.4:} or {3.34:}.", 2);
    // a paragraph filled again (wrap_ok: no line wider than the text's widest before, the words kept in order); an
    // empty line (a page's end) stays where it is
    g_wrap = true;
    wrap_ok("Set it to {3.6:}, {3.5:}, or {3.4:}, and use it by\\npressing it.\\n\\nNext page here.", 0);
    wrap_ok("Short line\\nthen {3.6:}, {3.5:}, or {3.4:} now.", 0);
    // Round 8 (the owner): an Info text of four full lines (made up here, shaped like the Skull Hammer's: a list on the
    // second line). By the estimate alone (no font) it keeps the game's text rather than take a fifth line; with a
    // font (here every letter 20 units, a space 12, near the game's message font: its lower-case letters are 10 to 32,
    // most 20 to 23) the words fit in its four lines within the box
    const char* hammer = "Hold this heavy tool of old and swing it\\nwith {3.6:}, {3.5:}, or {0.3:0000}{3.4:}{0.3:ffff}. It breaks crates "
                         "and\\nflattens wooden pegs. Bring it down hard\\nto knock nearby foes off their feet at once.";
    wrap_ok(hammer, 1);
    Widths even;
    for (char16_t u = 0x21; u < 0x250; u++) even.advance[u] = 20;
    even.advance[u' '] = 12, even.fallback = 20;
    wrap_ok(hammer, 0, &even);
    font_ok();
    if (fails) return std::printf("dpad_wording_test: %d failed\n", fails), 1;
    std::printf("dpad_wording_test: all passed\n");
    return 0;
}

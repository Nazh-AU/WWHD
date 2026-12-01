// SPDX-License-Identifier: MPL-2.0
// (this fork) Port wording: messages that describe the Wii U (the GamePad screen, the Pro Controller, Miiverse) say
// what works on this port instead. A port fix, on by default; turning "Switch wording" off (Settings > Mods,
// in-game settings page's Game tab; WWHD_PORT_WORDING=0) shows the game's own texts again.
//
// Where: the game's MSBT text lookup (0273A2E8: the text of a label index in a message file, r3 = msbt, r4 = index;
// returns the UTF-16 text in r3), a function hook (tools/recomp/hooks_mods.txt). The original runs first; if the
// text it returns is one of the texts below (same length and FNV-1a fingerprint over its UTF-16 units, control
// codes included), the port's version is returned instead. So a rule changes exactly the text it was written for:
// another region, language, fan translation or text mod (and the letters of story_mail, which replaces this
// function's result for mod letters) does not match and stays as it is. No game file is changed.
//
// A rule replaces whole lines (split at newline units outside control codes): `count` lines from line `first` of
// the original become `text`; the other lines stay the game's own. The new text is written with the game's control
// codes as {group.type:parameter bytes in hex}, e.g. {3.23:} the + button icon, {0.3:0001} / {0.3:ffff} colour on /
// off, {1.6:000a} a pause. Lines were kept within the original's longest line and the page breaks (4 lines a page
// in the dialogue box) where they were.
//
// Languages: the USA game's English, French and Spanish. German, Italian (European game) and Brazilian Portuguese
// (fan pack) have no rules yet: their texts stay unchanged until their originals can be fingerprinted.
// Built once per rule on first use into a host-only guest buffer (not in save states); nothing runs per frame
// beyond one pass over each looked-up text.
#include "mods.h"
#include "runtime.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

extern "C" void f_0273A2E8_orig(Cpu*);

namespace {
struct Edit {
    uint8_t first, count;
    const char* text;  // UTF-8 with {g.t:hex} control codes, lines separated by \n
};
struct Rule {
    const char* where;  // message file and label (for the log)
    const char* lang;
    uint32_t units;     // the original's length in UTF-16 units (without the terminator)
    uint32_t fnv;       // FNV-1a 32 over those units
    std::vector<Edit> edits;
};

const Rule kRules[] = {
#include "port_wording_table.inc"
};
constexpr size_t kRuleCount = sizeof(kRules) / sizeof(kRules[0]);

std::atomic<bool> g_on{[] { const char* e = std::getenv("WWHD_PORT_WORDING"); return !e || std::atoi(e) != 0; }()};
uint32_t g_built[kRuleCount] = {};  // guest address of each rule's text, 0 until first use (game thread)
bool g_bad[kRuleCount] = {};        // a rule whose edit did not fit its text (logged once, then left alone)

// WWHD_PORT_WORDING_TRACE=1 logs each replacement, =2 also every looked-up text (length, fingerprint, start)
int trace_level() {
    static const int level = [] { const char* e = std::getenv("WWHD_PORT_WORDING_TRACE"); return e ? std::atoi(e) : 0; }();
    return level;
}
bool trace() { return trace_level() >= 1; }

// UTF-8 + {g.t:hex} codes -> UTF-16 units
bool encode(const char* s, std::u16string& out) {
    while (*s) {
        if (*s == '{') {
            unsigned g = 0, t = 0;
            const char* p = s + 1;
            while (*p >= '0' && *p <= '9') g = g * 10 + unsigned(*p++ - '0');
            if (*p++ != '.') return false;
            while (*p >= '0' && *p <= '9') t = t * 10 + unsigned(*p++ - '0');
            if (*p++ != ':') return false;
            std::u16string params;
            while (*p && *p != '}') {
                unsigned v = 0;
                for (int k = 0; k < 4; k++, p++) {
                    const char ch = *p;
                    const int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1;
                    if (d < 0) return false;
                    v = v * 16 + unsigned(d);
                }
                params.push_back(char16_t(v));
            }
            if (*p != '}') return false;
            out.push_back(0x0E), out.push_back(char16_t(g)), out.push_back(char16_t(t)), out.push_back(char16_t(2 * params.size()));
            out += params;
            s = p + 1;
            continue;
        }
        const unsigned char c0 = static_cast<unsigned char>(*s);
        if (c0 < 0x80) out.push_back(c0), s += 1;
        else if ((c0 & 0xE0) == 0xC0 && s[1]) out.push_back(char16_t((c0 & 0x1F) << 6 | (s[1] & 0x3F))), s += 2;
        else if ((c0 & 0xF0) == 0xE0 && s[1] && s[2])
            out.push_back(char16_t((c0 & 0x0F) << 12 | (s[1] & 0x3F) << 6 | (s[2] & 0x3F))), s += 3;
        else return false;
    }
    return true;
}

// the original text's lines (unit ranges), split at newlines outside control codes
std::vector<std::pair<uint32_t, uint32_t>> lines_of(const std::u16string& t) {
    std::vector<std::pair<uint32_t, uint32_t>> lines;
    uint32_t start = 0;
    for (uint32_t i = 0; i < t.size();) {
        if (t[i] == 0x0E && i + 3 < t.size()) { i += 4 + t[i + 3] / 2; continue; }
        if (t[i] == u'\n') { lines.push_back({start, i}); start = i + 1; }
        i++;
    }
    lines.push_back({start, uint32_t(t.size())});
    return lines;
}

// the port's version of rule r's original `orig` (units), written into guest memory; 0 if an edit does not fit
uint32_t build(size_t r, const std::u16string& orig) {
    const auto lines = lines_of(orig);
    std::vector<std::u16string> out;
    for (const auto& [a, b] : lines) out.push_back(orig.substr(a, b - a));
    int shift = 0;
    for (const Edit& e : kRules[r].edits) {
        const int first = e.first + shift;
        if (first < 0 || size_t(first) + e.count > out.size()) return 0;
        std::vector<std::u16string> repl;  // an empty text removes the lines
        if (*e.text) {
            std::u16string u;
            if (!encode(e.text, u)) return 0;
            for (const auto& [a, b] : lines_of(u)) repl.push_back(u.substr(a, b - a));
        }
        out.erase(out.begin() + first, out.begin() + first + e.count);
        out.insert(out.begin() + first, repl.begin(), repl.end());
        shift += int(repl.size()) - int(e.count);
    }
    std::u16string text;
    for (size_t i = 0; i < out.size(); i++) {
        if (i) text.push_back(u'\n');
        text += out[i];
    }
    const uint32_t buf = mem::host_alloc(uint32_t(2 * (text.size() + 1)), 16);
    for (size_t i = 0; i < text.size(); i++) st16(buf + uint32_t(2 * i), text[i]);
    st16(buf + uint32_t(2 * text.size()), 0);
    return buf;
}
}  // namespace

namespace mods {
bool port_wording() { return g_on.load(std::memory_order_relaxed); }
void set_port_wording(bool on) { g_on.store(on, std::memory_order_relaxed); }
}  // namespace mods

extern "C" void hook_0273A2E8(Cpu* c) {
    f_0273A2E8_orig(c);
    const uint32_t text = c->r[3];
    if (!text || !mods::port_wording()) return;
    // one pass: length and fingerprint (texts are a few hundred units; looked up when a message or label is set)
    uint32_t h = 0x811C9DC5u, n = 0;
    // a control code (0x0E group type size, then size bytes of parameters) is taken whole: its parameters may be 0
    for (uint32_t skip = 0; n < 4096; n++) {
        const uint16_t u = ld16(text + 2 * n);
        if (skip) skip--;
        else if (u == 0) break;
        else if (u == 0x0E) skip = 3 + ld16(text + 2 * (n + 3)) / 2;
        h = (h ^ u) * 0x01000193u;
    }
    if (trace_level() >= 2) {
        char start[33] = {};
        for (uint32_t i = 0, k = 0; i < n && k < 32; i++) {
            const uint16_t u = ld16(text + 2 * i);
            if (u == 0x0E) { i += 3 + ld16(text + 2 * (i + 3)) / 2; continue; }
            start[k++] = u >= 0x20 && u < 0x7F ? char(u) : '.';
        }
        LOG("[wording] text %08X (lr %08X): %u units, fnv %08X \"%s\"", text, c->lr, n, h, start);
    }
    for (size_t r = 0; r < kRuleCount; r++) {
        if (kRules[r].units != n || kRules[r].fnv != h || g_bad[r]) continue;
        if (!g_built[r]) {
            std::u16string orig(n, u'\0');
            for (uint32_t i = 0; i < n; i++) orig[i] = char16_t(ld16(text + 2 * i));
            g_built[r] = build(r, orig);
            if (!g_built[r]) {
                g_bad[r] = true;
                LOG("[wording] %s (%s): the rule does not fit the text, left as the game's", kRules[r].where, kRules[r].lang);
                return;
            }
        }
        if (trace()) LOG("[wording] %s (%s) replaced", kRules[r].where, kRules[r].lang);
        c->r[3] = g_built[r];
        return;
    }
}

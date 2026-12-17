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
//
// (this fork, 17 Dec 2026, D-pad items round 6) Two more passes, each only while its mod is on, whatever "Switch
// wording" is set to: "Aim with ZR"'s rules (aim_wording_table.inc, English, French and Spanish: ZR switching arrows
// becomes L; the bow's and hookshot's Info say ZR fires and B puts them away), matched on the game's text before the
// port's rules; then D-pad items' lists (dpad_wording.h: "Y, X, or R" becomes "Y, X, R, or [d-pad]" in any
// language), on the text as it is after the rules.
#include "mods.h"
#include "dpad_wording.h"
#include "runtime.h"

#include <map>
#include <mutex>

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
const Rule kAimRules[] = {
#include "aim_wording_table.inc"
};
constexpr size_t kAimRuleCount = sizeof(kAimRules) / sizeof(kAimRules[0]);
uint32_t g_aim_built[kAimRuleCount] = {};
bool g_aim_bad[kAimRuleCount] = {};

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

uint32_t to_guest(const std::u16string& text) {
    const uint32_t buf = mem::host_alloc(uint32_t(2 * (text.size() + 1)), 16);
    for (size_t i = 0; i < text.size(); i++) st16(buf + uint32_t(2 * i), text[i]);
    st16(buf + uint32_t(2 * text.size()), 0);
    return buf;
}
// the port's version of rule r's original `orig` (units), written into guest memory; 0 if an edit does not fit
uint32_t build(const Rule* rules, size_t r, const std::u16string& orig) {
    const auto lines = lines_of(orig);
    std::vector<std::u16string> out;
    for (const auto& [a, b] : lines) out.push_back(orig.substr(a, b - a));
    int shift = 0;
    for (const Edit& e : rules[r].edits) {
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
    return to_guest(text);
}

// a text's length and fingerprint (a control code is taken whole: its parameters may be 0); `icons`: it has an item
// button's icon (group 3, types 4..6)
uint32_t measure(uint32_t text, uint32_t& n, bool* icons = nullptr) {
    uint32_t h = 0x811C9DC5u;
    n = 0;
    for (uint32_t skip = 0; n < 4096; n++) {
        const uint16_t u = ld16(text + 2 * n);
        if (skip) skip--;
        else if (u == 0) break;
        else if (u == 0x0E) {
            skip = 3 + ld16(text + 2 * (n + 3)) / 2;
            if (icons && ld16(text + 2 * (n + 1)) == 3 && ld16(text + 2 * (n + 2)) >= 4 && ld16(text + 2 * (n + 2)) <= 6) *icons = true;
        }
        h = (h ^ u) * 0x01000193u;
    }
    return h;
}
std::u16string read_text(uint32_t text, uint32_t n) {
    std::u16string s(n, u'\0');
    for (uint32_t i = 0; i < n; i++) s[i] = char16_t(ld16(text + 2 * i));
    return s;
}
// the first rule of `rules` for this text: its built version (0: none, or it does not fit)
uint32_t apply_rules(const Rule* rules, size_t count, uint32_t* built, bool* bad, uint32_t text, uint32_t n, uint32_t h) {
    for (size_t r = 0; r < count; r++) {
        if (rules[r].units != n || rules[r].fnv != h || bad[r]) continue;
        if (!built[r]) {
            built[r] = build(rules, r, read_text(text, n));
            if (!built[r]) {
                bad[r] = true;
                LOG("[wording] %s (%s): the rule does not fit the text, left as the game's", rules[r].where, rules[r].lang);
                return 0;
            }
        }
        if (trace()) LOG("[wording] %s (%s) replaced", rules[r].where, rules[r].lang);
        return built[r];
    }
    return 0;
}
// texts the d-pad pass leaves alone (length, fingerprint): the bags' "press Y, X, or R to see what's inside" (the
// d-pad alone moves the cursor there) and a story line, in the USA game's three languages
struct Skip { uint32_t units, fnv; };
const Skip kDpadSkip[] = {
#include "dpad_wording_skip.inc"
};
// D-pad items: the text with its item-button lists naming the d-pad (0: no list in it); built once per text
uint32_t dpad_lists(uint32_t text) {
    uint32_t n = 0;
    bool icons = false;
    const uint32_t h = measure(text, n, &icons);
    if (!icons) return 0;
    for (const Skip& s : kDpadSkip)
        if (s.units == n && s.fnv == h) return 0;
    static std::mutex mu;
    static std::map<uint64_t, uint32_t> done;  // (fingerprint, length) -> the built text, 0 none
    std::lock_guard lk(mu);
    const uint64_t key = uint64_t(h) << 32 | n;
    if (const auto it = done.find(key); it != done.end()) return it->second;
    int lists = 0;
    const std::u16string out = mods::dpad_wording::add_dpad(read_text(text, n), &lists);
    const uint32_t buf = lists ? to_guest(out) : 0;
    done[key] = buf;
    if (lists && trace()) LOG("[wording] d-pad named in %d list(s) of a text (%u units, fnv %08X)", lists, n, h);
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
    const bool aim = mods::aim_controls(), port = mods::port_wording(), dpad = mods::dpad_items();
    if (!text || !(aim || port || dpad)) return;
    if (aim || port) {
        uint32_t n = 0;
        const uint32_t h = measure(text, n);
        if (trace_level() >= 2) {
            char start[33] = {};
            for (uint32_t i = 0, k = 0; i < n && k < 32; i++) {
                const uint16_t u = ld16(text + 2 * i);
                if (u == 0x0E) { i += 3 + ld16(text + 2 * (i + 3)) / 2; continue; }
                start[k++] = u >= 0x20 && u < 0x7F ? char(u) : '.';
            }
            LOG("[wording] text %08X (lr %08X): %u units, fnv %08X \"%s\"", text, c->lr, n, h, start);
        }
        uint32_t built = aim ? apply_rules(kAimRules, kAimRuleCount, g_aim_built, g_aim_bad, text, n, h) : 0;
        if (!built && port) built = apply_rules(kRules, kRuleCount, g_built, g_bad, text, n, h);
        if (built) c->r[3] = built;
    }
    if (dpad)
        if (const uint32_t listed = dpad_lists(c->r[3])) c->r[3] = listed;
}

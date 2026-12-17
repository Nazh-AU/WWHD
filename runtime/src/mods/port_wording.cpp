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
// A rule is a list of find-and-replace patches on the player's own text (Round 8, the owner: the repository holds no copy
// of the game's text, only the changes): at UTF-16 unit `pos` of the original, `del` units are removed and `text`
// put in; everything else stays the game's own. The patches come in order and do not overlap. The new words are
// written with the game's control codes as {group.type:parameter bytes in hex}, e.g. {3.23:} the + button icon,
// {0.3:0001} / {0.3:ffff} colour on / off, {1.6:000a} a pause, and \n a line break. Lines were kept within the
// original's longest line and the page breaks (4 lines a page in the dialogue box) where they were.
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
#include "font_widths.h"
#include "game_layouts.h"
#include "runtime.h"

#include <map>
#include <mutex>
#include <thread>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

extern "C" void f_0273A2E8_orig(Cpu*);

namespace {
struct Edit {
    uint16_t pos, del;  // where in the original (UTF-16 units) and how many units go
    const char* text;   // what comes in: UTF-8 with {g.t:hex} control codes, \n a line break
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

uint32_t to_guest(const std::u16string& text) {
    const uint32_t buf = mem::host_alloc(uint32_t(2 * (text.size() + 1)), 16);
    for (size_t i = 0; i < text.size(); i++) st16(buf + uint32_t(2 * i), text[i]);
    st16(buf + uint32_t(2 * text.size()), 0);
    return buf;
}
// the port's version of rule r's original `orig` (units), written into guest memory; 0 if a patch does not fit
uint32_t build(const Rule* rules, size_t r, const std::u16string& orig) {
    std::u16string text;
    size_t at = 0;
    for (const Edit& e : rules[r].edits) {
        if (e.pos < at || size_t(e.pos) + e.del > orig.size()) return 0;
        text.append(orig, at, e.pos - at);
        if (!encode(e.text, text)) return 0;
        at = size_t(e.pos) + e.del;
    }
    text.append(orig, at, std::u16string::npos);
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
// The message font's widths (CKingMsg.bffnt from the player's game, read once on a thread from the first lookup): the
// d-pad's lists are laid out with them (dpad_wording.h). Null while it is read, or if it can't be (then the estimate).
std::atomic<int> g_font_state{0};  // 0 not read, 1 reading, 2 read, 3 not readable
mods::font_widths::Widths g_font;  // (written before the state turns 2)
const mods::font_widths::Widths* message_font() {
    int expected = 0;
    if (g_font_state.compare_exchange_strong(expected, 1))
        std::thread([] {
            game_layouts::Bytes bytes;
            std::string error;
            mods::font_widths::Widths w;
            bool read = false;
            for (int tries = 0; tries < 300; tries++) {  // (the game opens its 2D pack at start: waits up to 5 minutes)
                error.clear();
                read = game_layouts::file("CKingMsg_bffnt", "CKingMsg.bffnt", bytes, error);
                if (read || error != "the game's 2D pack is not open yet") break;
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
            if (read && mods::font_widths::parse(bytes.data(), bytes.size(), w)) {
                LOG("[wording] the message font's widths: %zu characters (CKingMsg.bffnt)", w.advance.size());
                g_font = std::move(w);
                g_font_state.store(2, std::memory_order_release);
            } else {
                LOG("[wording] the message font can't be read (%s): the d-pad's lists are laid out by an estimate",
                    error.empty() ? "no widths in it" : error.c_str());
                g_font_state.store(3, std::memory_order_release);
            }
        }).detach();
    return g_font_state.load(std::memory_order_acquire) == 2 ? &g_font : nullptr;
}
// D-pad items: the text with its item-button lists naming the d-pad (0: no list in it, or it would not keep its
// lines); built once per text (not kept while the font is still being read)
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
    const mods::font_widths::Widths* font = message_font();
    static std::map<uint64_t, uint32_t> provisional;  // (by the estimate while the font is read: built once too)
    const bool final = font || g_font_state.load(std::memory_order_acquire) == 3;
    if (!final)
        if (const auto it = provisional.find(key); it != provisional.end()) return it->second;
    int lists = 0, kept = 0;
    const std::u16string out = mods::dpad_wording::add_dpad(read_text(text, n), &lists, &kept, font);
    const uint32_t buf = lists ? to_guest(out) : 0;
    (final ? done : provisional)[key] = buf;
    if (kept) LOG("[wording] a text's list left without the d-pad: it would not keep its lines (%u units, fnv %08X)", n, h);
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
    if (dpad) message_font();  // (starts reading the font's widths early)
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

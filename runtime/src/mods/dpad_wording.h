// SPDX-License-Identifier: MPL-2.0
// (this fork, 2026-12-17) D-pad items' wording: the game's help texts that list the item buttons ("Set it to Y, X, or
// R") name the d-pad too, while D-pad items is on (port_wording.cpp's text lookup hook, after the port's own rules).
//
// The list is found by its button icons, not by words, so every language the game can show is covered (the USA game's
// English, French and Spanish were checked here; German, Italian and a fan Portuguese pack follow the same icons): the
// three item-button icons (control code group 3, types 6 Y, 5 X, 4 R, each once) with nothing between the first two
// but spaces, commas, line breaks and colour codes, and between the last two the same plus at most one short word (the
// language's "or" / "and"). It becomes the four-item list of the same language: the first two and their separator as
// they were, ", " and the third, the old last separator (with its word), then the d-pad icon (group 3 type 34, the
// game's own, as in "press up on [d-pad] to hold the Wind Waker"):
//   "Y, X, or R" -> "Y, X, R, or [d-pad]", "Y, X ou R" -> "Y, X, R ou [d-pad]", "Y,\nX, or R" -> "Y,\nX, R, or [d-pad]".
// A list already followed by the d-pad icon is left alone. This header is pure (dpad_wording_test checks it).
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace mods::dpad_wording {

constexpr char16_t kCode = 0x0E;
constexpr char16_t kIconGroup = 3, kY = 6, kX = 5, kR = 4, kDpad = 34;

// the control code at i: its length in units (0 when t[i] is not one, or it runs past the end)
inline size_t code_len(const std::u16string& t, size_t i) {
    if (i + 3 >= t.size() || t[i] != kCode) return 0;
    const size_t n = 4 + t[i + 3] / 2;
    return i + n <= t.size() ? n : 0;
}
inline int button_icon(const std::u16string& t, size_t i) {
    const size_t n = code_len(t, i);
    if (n != 4 || t[i + 1] != kIconGroup) return -1;
    const char16_t ty = t[i + 2];
    return ty == kY || ty == kX || ty == kR ? int(ty) : -1;
}
inline bool is_letter(char16_t u) {
    return (u >= u'a' && u <= u'z') || (u >= u'A' && u <= u'Z') || (u >= 0xC0 && u <= 0x24F && u != 0xD7 && u != 0xF7);
}
// a separator from i: spaces, commas, line breaks, colour and other group-0 codes, and (when `word`) one word of at most
// 6 letters. Returns where it ends (the next unit), or npos when something else comes first.
inline size_t separator(const std::u16string& t, size_t i, bool word) {
    bool had_word = false;
    while (i < t.size()) {
        const char16_t u = t[i];
        if (u == kCode) {
            const size_t n = code_len(t, i);
            if (!n || t[i + 1] != 0) return i;  // (an icon or another code: the separator ends)
            i += n;
            continue;
        }
        if (u == u' ' || u == u',' || u == u'\n' || u == 0x3001) { i++; continue; }
        if (word && !had_word && is_letter(u)) {
            size_t j = i;
            while (j < t.size() && is_letter(t[j])) j++;
            if (j - i > 6) return std::u16string::npos;
            had_word = true;
            i = j;
            continue;
        }
        return i;
    }
    return i;
}

inline std::u16string icon(char16_t type) { return std::u16string{kCode, kIconGroup, type, 0}; }

// ---- keeping the lines in their box ----
// A changed list is about three characters longer. The paragraph it is in (its run of lines that are not empty) is
// filled again, word by word, within the text's widest line before the change (the game's author fitted that one to
// the box), so a line never ends wider than that. When the words need one more line than the paragraph had, it gets
// one (Round 7, the owner: the Skull Hammer's Info ended "shock wav" / "e." when its last line could not fit; the game's
// Info box grows by a line, and a line break between words reads better than the game's break inside a word).
// Width is an estimate of the game's proportional font (its own glyph widths are not used): thousandths of an em per
// character, from a common sans-serif's proportions, a button icon as a wide glyph (on the console the icons are
// about 1.6 times a letter's width).
inline int char_width(char16_t u) {
    switch (u) {
    case u' ': return 280;
    case u'i': case u'l': case u'j': case u'I': case u'\'': case u'.': case u',': case u':': case u';': case u'!':
    case u'|': case 0xEC: case 0xED: case 0xEE: case 0xEF: return 260;
    case u'f': case u't': case u'r': case u'(': case u')': case u'-': return 360;
    case u'm': case u'M': case u'W': return 860;
    case u'w': case 0xC6: case 0xE6: case 0x152: case 0x153: return 760;
    default: break;
    }
    if (u >= u'A' && u <= u'Z') return 660;
    if (u >= 0xC0 && u <= 0xDE) return 660;
    if (u >= u'0' && u <= u'9') return 560;
    return 540;
}
constexpr int kIconWidth = 1250;  // measured on ZeldaSW2 (17 Dec, round 7): an icon is about 2.3 letters wide
inline int width(const std::u16string& t, size_t a, size_t b) {
    int w = 0;
    for (size_t i = a; i < b;) {
        if (const size_t n = code_len(t, i)) {
            if (t[i + 1] == kIconGroup) w += kIconWidth;
            i += n;
            continue;
        }
        w += char_width(t[i]), i++;
    }
    return w;
}
using Line = std::u16string;
inline std::vector<Line> split_lines(const std::u16string& t) {
    std::vector<Line> out(1);
    for (size_t i = 0; i < t.size();) {
        if (const size_t n = code_len(t, i)) { out.back().append(t, i, n), i += n; continue; }
        if (t[i] == u'\n') out.emplace_back();
        else out.back().push_back(t[i]);
        i++;
    }
    return out;
}
inline int line_width(const Line& l) { return width(l, 0, l.size()); }
inline bool blank(const Line& l) {
    for (char16_t u : l)
        if (u != u' ') return false;
    return true;
}
// the paragraph's words (split at spaces outside control codes; codes stay with their word)
inline std::vector<Line> words_of(const std::vector<Line>& lines, size_t a, size_t b) {
    std::vector<Line> words;
    for (size_t i = a; i < b; i++) {
        const Line& l = lines[i];
        Line w;
        for (size_t k = 0; k < l.size();) {
            if (const size_t n = code_len(l, k)) { w.append(l, k, n), k += n; continue; }
            if (l[k] == u' ') {
                if (!w.empty()) words.push_back(w), w.clear();
            } else {
                w.push_back(l[k]);
            }
            k++;
        }
        if (!w.empty()) words.push_back(w);
    }
    return words;
}
// the paragraph's lines [a, b) filled again within `budget`; returns the lines it now takes
inline std::vector<Line> fill(const std::vector<Line>& words, int budget) {
    std::vector<Line> out;
    const int space = char_width(u' ');
    for (const Line& w : words) {
        if (!out.empty() && line_width(out.back()) + space + line_width(w) <= budget) out.back() += u" " + w;
        else out.push_back(w);
    }
    return out;
}
inline std::u16string join_lines(const std::vector<Line>& lines) {
    std::u16string out;
    for (size_t i = 0; i < lines.size(); i++) {
        if (i) out.push_back(u'\n');
        out += lines[i];
    }
    return out;
}
inline bool has_dpad(const Line& l) {
    for (size_t i = 0; i < l.size();) {
        if (const size_t n = code_len(l, i)) {
            if (n == 4 && l[i + 1] == kIconGroup && l[i + 2] == kDpad) return true;
            i += n;
            continue;
        }
        i++;
    }
    return false;
}

// The text with every item-button list naming the d-pad as well; `changed` how many lists were, `grown` how many
// paragraphs took one more line than before.
inline std::u16string add_dpad_lists(const std::u16string& t, int* changed);
inline std::u16string add_dpad(const std::u16string& t, int* changed = nullptr, int* grown = nullptr) {
    int n = 0;
    std::u16string out = add_dpad_lists(t, &n);
    if (changed) *changed = n;
    if (grown) *grown = 0;
    if (!n) return out;
    const std::vector<Line> before = split_lines(t);
    int budget = 0;
    for (const Line& l : before) budget = std::max(budget, line_width(l));
    std::vector<Line> lines = split_lines(out);
    for (size_t a = 0; a < lines.size();) {
        if (blank(lines[a])) { a++; continue; }
        size_t b = a;
        bool changed_here = false, too_long = false;
        while (b < lines.size() && !blank(lines[b])) {
            changed_here |= has_dpad(lines[b]);
            too_long |= line_width(lines[b]) > budget;
            b++;
        }
        if (changed_here && too_long) {
            // as few lines as fit, at least as many as before (a dialogue page keeps its lines), balanced: the
            // narrowest width that still fits them, so the lines end about even as the game's authors wrote them
            const std::vector<Line> words = words_of(lines, a, b);
            std::vector<Line> filled = fill(words, budget);
            const size_t want = std::max(filled.size(), b - a);
            if (filled.size() > b - a && grown) ++*grown;
            int lo = 0, hi = budget;  // fill(words, hi) fits in `want` lines
            while (lo + 1 < hi) {
                const int mid = (lo + hi) / 2;
                (fill(words, mid).size() <= want ? hi : lo) = mid;
            }
            filled = fill(words, hi);
            const size_t extra = filled.size() > b - a ? filled.size() - (b - a) : 0;
            lines.erase(lines.begin() + long(a), lines.begin() + long(b));
            lines.insert(lines.begin() + long(a), filled.begin(), filled.end());
            b = a + filled.size();
            // a grown paragraph followed by two or more empty lines (a dialogue's page padding) gives one of them up, so
            // the text keeps its line count and the next pages start where they did; a single empty line between two
            // paragraphs stays
            for (size_t k = 0; k < extra && b + 1 < lines.size() && blank(lines[b]) && blank(lines[b + 1]); k++)
                lines.erase(lines.begin() + long(b));
        }
        a = b;
    }
    return join_lines(lines);
}

inline std::u16string add_dpad_lists(const std::u16string& t, int* changed) {
    std::u16string out;
    int n = 0;
    size_t i = 0;
    while (i < t.size()) {
        const int a = button_icon(t, i);
        if (a >= 0) {
            const size_t s1 = i + 4, e1 = separator(t, s1, false);
            const int b = e1 != std::u16string::npos && e1 > s1 ? button_icon(t, e1) : -1;
            if (b >= 0 && b != a) {
                const size_t s2 = e1 + 4, e2 = separator(t, s2, true);
                const int c = e2 != std::u16string::npos && e2 > s2 ? button_icon(t, e2) : -1;
                if (c >= 0 && c != a && c != b) {
                    const size_t end = e2 + 4;
                    // already a longer list (another icon right after) or already with the d-pad: as it is
                    const size_t after = separator(t, end, true);
                    const bool longer = after != std::u16string::npos && after > end && after + 3 < t.size() &&
                                        code_len(t, after) == 4 && t[after + 1] == kIconGroup;
                    if (!longer) {
                        out.append(t, i, e1 + 4 - i);           // first, separator, second
                        out += u", ";
                        out.append(t, e2, 4);                   // third
                        out.append(t, s2, e2 - s2);             // the old last separator, its word
                        out += icon(kDpad);
                        i = end;
                        n++;
                        continue;
                    }
                }
            }
        }
        const size_t len = code_len(t, i);
        if (len) out.append(t, i, len), i += len;
        else out.push_back(t[i++]);
    }
    if (changed) *changed = n;
    return n ? out : t;
}

}  // namespace mods::dpad_wording

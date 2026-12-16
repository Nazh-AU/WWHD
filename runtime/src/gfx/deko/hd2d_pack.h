// (v0.5.2) HD packs: pack.json, the file setup's HD textures step (tools/hdpack/hdpack.py) writes next to a pack's
// textures. The runtime reads it when it first looks at a pack folder (hd2d.cpp scan): the [hd2d] log names the pack's
// tool commit and model, and a pack whose format is older than this build's (kPackFormat) is still used, but the Video
// tab's help line asks for setup to be run again. A pack without pack.json (made by hand, or by the tools before setup
// had this step) is used as before, with no such line. No deko3d here: runtime/tools/hd2d_pack_test.cpp tests it on a PC.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <string>

namespace gfxdk::hd2d {

// pack.json's format version this build knows (tools/hdpack/hdpack.py FORMAT)
constexpr int kPackFormat = 1;

struct PackInfo {
    bool present = false;  // pack.json was found and read
    bool valid = false;    // ... and it is a JSON object with a whole-number "format"
    int format = 0, scale = 0;
    long textures = -1;  // -1: not given
    std::string kind, model, toolCommit, made, upscaler, titleId, gameVersion, region;
    std::string why;  // (not valid) what was wrong

    bool older() const { return valid && format < kPackFormat; }
    bool newer() const { return valid && format > kPackFormat; }
};

namespace packjson {
// A small JSON reader for pack.json: walks the whole text (objects, arrays, strings, numbers, true / false / null),
// and hands every string or number found at an object key to visit(path, value) as text, where path is the keys from
// the top joined with '.' (for example "game.region"). Array elements are walked, not visited. false: not JSON (why).
struct Reader {
    explicit Reader(const std::string& text) : s(text) {}
    const std::string& s;
    size_t i = 0;
    std::string why;
    int depth = 0;

    void ws() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
    }
    bool fail(const char* w) {
        if (why.empty()) why = std::string(w) + " at byte " + std::to_string(i);
        return false;
    }
    bool string(std::string& out) {
        if (i >= s.size() || s[i] != '"') return fail("a string expected");
        i++;
        while (i < s.size() && s[i] != '"') {
            char c = s[i++];
            if (c == '\\') {
                if (i >= s.size()) return fail("an unfinished escape");
                const char e = s[i++];
                switch (e) {
                case 'n': c = '\n'; break;
                case 't': c = '\t'; break;
                case 'r': c = '\r'; break;
                case 'b': c = '\b'; break;
                case 'f': c = '\f'; break;
                case 'u':  // (pack.json is ASCII; any \uXXXX is kept as '?')
                    if (i + 4 > s.size()) return fail("an unfinished \\u escape");
                    i += 4;
                    c = '?';
                    break;
                default: c = e; break;  // \" \\ \/
                }
            } else if (static_cast<unsigned char>(c) < 0x20) {
                return fail("a control character in a string");
            }
            out += c;
        }
        if (i >= s.size()) return fail("an unfinished string");
        i++;
        return true;
    }
    template <class Visit> bool value(const std::string& path, Visit& visit) {
        ws();
        if (i >= s.size()) return fail("a value expected");
        if (++depth > 32) return fail("nested too deep");
        bool ok = true;
        const char c = s[i];
        if (c == '{') {
            i++;
            ws();
            if (i < s.size() && s[i] == '}') i++;
            else
                for (;;) {
                    ws();
                    std::string key;
                    if (!string(key)) { ok = false; break; }
                    ws();
                    if (i >= s.size() || s[i] != ':') { ok = fail("':' expected"); break; }
                    i++;
                    if (!value(path.empty() ? key : path + "." + key, visit)) { ok = false; break; }
                    ws();
                    if (i < s.size() && s[i] == ',') { i++; continue; }
                    if (i < s.size() && s[i] == '}') { i++; break; }
                    ok = fail("',' or '}' expected");
                    break;
                }
        } else if (c == '[') {
            i++;
            ws();
            if (i < s.size() && s[i] == ']') i++;
            else
                for (;;) {
                    if (!value(path + "[]", visit)) { ok = false; break; }
                    ws();
                    if (i < s.size() && s[i] == ',') { i++; continue; }
                    if (i < s.size() && s[i] == ']') { i++; break; }
                    ok = fail("',' or ']' expected");
                    break;
                }
        } else if (c == '"') {
            std::string v;
            ok = string(v);
            if (ok && !path.empty()) visit(path, v, true);
        } else if (c == '-' || (c >= '0' && c <= '9')) {
            const size_t b = i;
            while (i < s.size() && (s[i] == '-' || s[i] == '+' || s[i] == '.' || s[i] == 'e' || s[i] == 'E' ||
                                    (s[i] >= '0' && s[i] <= '9')))
                i++;
            if (!path.empty()) visit(path, s.substr(b, i - b), false);
        } else if (s.compare(i, 4, "true") == 0 || s.compare(i, 4, "null") == 0) {
            i += 4;
        } else if (s.compare(i, 5, "false") == 0) {
            i += 5;
        } else {
            ok = fail("an unknown value");
        }
        depth--;
        return ok;
    }
};

// a whole number in text ("12", "-3"); false for anything else ("1.5", "", "x")
inline bool whole(const std::string& t, long& out) {
    if (t.empty() || t.size() > 18) return false;
    char* end = nullptr;
    const long v = std::strtol(t.c_str(), &end, 10);
    if (!end || *end) return false;
    out = v;
    return true;
}
}  // namespace packjson

// pack.json's text into info (present is set by the caller, who read the file). Keys it does not know are ignored, so a
// newer setup can add some; a missing or non-numeric "format" makes the file not valid.
inline PackInfo parse_pack_info(const std::string& text) {
    PackInfo info;
    info.present = true;
    packjson::Reader r(text);
    bool haveFormat = false, isObject = false;
    r.ws();
    isObject = r.i < text.size() && text[r.i] == '{';
    auto visit = [&](const std::string& path, const std::string& v, bool isString) {
        long n = 0;
        if (!isString) {  // the numbers
            if (!packjson::whole(v, n)) return;
            if (path == "format") {
                info.format = int(n);
                haveFormat = true;
            } else if (path == "scale") {
                info.scale = int(n);
            } else if (path == "textures") {
                info.textures = n;
            }
            return;
        }
        if (path == "kind") info.kind = v;
        else if (path == "model") info.model = v;
        else if (path == "tool_commit") info.toolCommit = v;
        else if (path == "made") info.made = v;
        else if (path == "upscaler") info.upscaler = v;
        else if (path == "game.title_id") info.titleId = v;
        else if (path == "game.version") info.gameVersion = v;
        else if (path == "game.region") info.region = v;
    };
    if (!isObject) {
        info.why = "not a JSON object";
        return info;
    }
    if (!r.value(std::string(), visit)) {
        info.why = r.why;
        return info;
    }
    r.ws();
    if (r.i != text.size()) {
        info.why = "text after the object";
        return info;
    }
    if (!haveFormat) {
        info.why = "no whole-number \"format\"";
        return info;
    }
    info.valid = true;
    return info;
}

// one line for the log: "format 1, 2d, 2x, 1530 textures, model realesr-animevideov3, tool commit cad8e904, made
// 2026-12-16T05:09:10+11:00, game USA 0005000010143500 v0", plus "older than this build's format N: run setup again" or
// "newer than this build knows (N)"
inline std::string describe(const PackInfo& p) {
    if (!p.present) return "no pack.json (made by hand or by older tools)";
    if (!p.valid) return "pack.json not read (" + p.why + "): used as a pack without one";
    std::string s = "format " + std::to_string(p.format);
    if (!p.kind.empty()) s += ", " + p.kind;
    if (p.scale) s += ", " + std::to_string(p.scale) + "x";
    if (p.textures >= 0) s += ", " + std::to_string(p.textures) + " textures";
    s += ", model " + (p.model.empty() ? std::string("?") : p.model);
    s += ", tool commit " + (p.toolCommit.empty() ? std::string("?") : p.toolCommit);
    if (!p.made.empty()) s += ", made " + p.made;
    if (!p.region.empty() || !p.titleId.empty())
        s += ", game " + p.region + (p.region.empty() ? "" : " ") + p.titleId + (p.gameVersion.empty() ? "" : " v" + p.gameVersion);
    if (p.older()) s += "; older than this build's format " + std::to_string(kPackFormat) + ": run setup again";
    else if (p.newer()) s += "; newer than this build knows (" + std::to_string(kPackFormat) + "): used as far as it can be";
    return s;
}

}  // namespace gfxdk::hd2d

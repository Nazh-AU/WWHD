// (v0.6.0) HD packs' pack.json (gfx/deko/hd2d_pack.h): setup's file as tools/hdpack/hdpack.py writes it, older and
// newer formats, broken files, and the log line. No game files.
#include "gfx/deko/hd2d_pack.h"

#include <cassert>
#include <cstdio>
#include <string>

using namespace gfxdk::hd2d;

namespace {
// what hdpack.py wrote for the 16 Dec test pack (json.dump, indent=1)
const char* kSetup = R"({
 "format": 1,
 "kind": "2d",
 "scale": 2,
 "model": "realesr-animevideov3",
 "tool_commit": "cad8e904",
 "textures": 1530,
 "kept_original": 15,
 "bytes": 245791604,
 "game": {
  "title_id": "0005000010143500",
  "version": "0",
  "region": "USA"
 },
 "made": "2026-12-16T05:09:10+11:00",
 "upscaler": "realesrgan-ncnn-vulkan 20220424"
}
)";

bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }
}  // namespace

int main() {
    {  // setup's own file
        const PackInfo p = parse_pack_info(kSetup);
        assert(p.present && p.valid);
        assert(p.format == 1 && p.scale == 2 && p.textures == 1530);
        assert(p.kind == "2d" && p.model == "realesr-animevideov3" && p.toolCommit == "cad8e904");
        assert(p.titleId == "0005000010143500" && p.gameVersion == "0" && p.region == "USA");
        assert(p.made == "2026-12-16T05:09:10+11:00" && p.upscaler == "realesrgan-ncnn-vulkan 20220424");
        assert(!p.older() && !p.newer());
        const std::string d = describe(p);
        assert(has(d, "format 1") && has(d, "2d") && has(d, "2x") && has(d, "1530 textures"));
        assert(has(d, "model realesr-animevideov3") && has(d, "tool commit cad8e904") && has(d, "game USA 0005000010143500 v0"));
        assert(!has(d, "older") && !has(d, "newer"));
        std::printf("setup's pack.json: %s\n", d.c_str());
    }
    {  // an older format: still valid, flagged
        const PackInfo p = parse_pack_info(R"({"format": 0, "model": "m", "tool_commit": "abc"})");
        assert(p.valid && p.older() && !p.newer());
        assert(has(describe(p), "run setup again"));
    }
    {  // a newer format, with keys this build does not know (objects, arrays, true/false/null, escapes, floats)
        const PackInfo p = parse_pack_info(
            "{\"format\":2,\"new\":{\"a\":[1,2,{\"b\":\"x\"}],\"c\":true,\"d\":null,\"e\":false},\"f\":-1.5e3,"
            "\"model\":\"m\\\"q\\\\\\u00e9\",\"scale\":4}");
        assert(p.valid && p.newer() && !p.older() && p.scale == 4);
        assert(p.model == "m\"q\\?");
        assert(has(describe(p), "newer than this build knows"));
    }
    {  // nested keys are not mistaken for the top ones
        const PackInfo p = parse_pack_info(R"({"format": 1, "game": {"model": "inner", "format": 7}})");
        assert(p.valid && p.format == 1 && p.model.empty());
    }
    {  // not valid: no format, a string format, a fractional one, broken JSON, an array, trailing text, empty
        const char* bad[] = {R"({"model": "m"})", R"({"format": "1"})", R"({"format": 1.5})", R"({"format": 1,)",
                             R"({"format": 1 "kind": "2d"})", R"([1, 2])", R"({"format": 1} x)", "", "   ",
                             R"({"format": 1, "model": "unfinished)", "{\"format\": 1, \"k\": \"a\x01b\"}"};
        for (const char* b : bad) {
            const PackInfo p = parse_pack_info(b);
            assert(p.present && !p.valid && !p.older() && !p.newer() && !p.why.empty());
            assert(has(describe(p), "pack.json not read"));
        }
    }
    {  // deep nesting stops
        std::string deep(100, '[');
        const PackInfo p = parse_pack_info("{\"format\":1,\"x\":" + deep + "}");
        assert(!p.valid);
    }
    {  // no pack.json at all (a hand-made pack): not older
        const PackInfo p;
        assert(!p.present && !p.valid && !p.older());
        assert(has(describe(p), "no pack.json"));
    }
    std::printf("hd2d_pack_test: all passed\n");
    return 0;
}

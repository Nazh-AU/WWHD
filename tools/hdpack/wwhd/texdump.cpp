// SPDX-License-Identifier: MPL-2.0
// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
// was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
// From sw2-upscale dd3a066 (WWHD adapter); code only, no game data.
// texdump: detile GX2 texture level 0 from a file exactly as the runtime's decode_level (gfx/deko/surfaces.cpp,
// slow path) does, and print the HD-texture key (HASH.md): fnv() of the level's guest bytes, surfSize long.
// Built against the runtime's own Cemu LatteAddrLib (runtime/third_party/cemu), so sizes and layouts match.
//
// Input (stdin), one job per line, whitespace separated:
//   in_path offset avail gx2format width height depth dim tilemode swizzle out_path [level mipoffset]
// (avail: bytes of the file from offset that belong to the texture; swizzle: the GX2Surface swizzle word)
// Output (stdout), one line per job:
//   OK out_path surfSize hash16 pitch hwTileMode bpp     or     ERR in_path reason
// out_path gets the level detiled: rows of blocks (compressed) or texels, the guest's own bytes (no conversion).
// out_path "-": only the hash (nothing detiled or written).
// level (default 0) > 0: that mip level, as the runtime's layout() finds it: level 1 at mipoffset (the file offset of
// the mip data), further levels by CalculateMipAndSliceAddr; avail is then the bytes from mipoffset. The hash printed
// is that level's (the HD key is always level 0's).
#include "Cafe/HW/Latte/LatteAddrLib/LatteAddrLib.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

// a copy of gfx/deko/surfaces.cpp fnv() (the runtime's per-level content hash)
static uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h[4] = {0x9E3779B97F4A7C15ull, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull, 0x27D4EB2F165667C5ull};
    size_t i = 0;
    for (; n - i >= 32; i += 32)
        for (int l = 0; l < 4; l++) {
            uint64_t word;
            memcpy(&word, p + i + l * 8, sizeof(word));
            h[l] = (h[l] ^ word) * 0xFF51AFD7ED558CCDull;
            h[l] ^= h[l] >> 32;
        }
    uint64_t r = h[0] ^ (h[1] * 31) ^ (h[2] * 1009) ^ (h[3] * 65537);
    for (; i < n; ++i) r = (r ^ p[i]) * 0x100000001B3ull;
    return r ^ (r >> 29) ^ uint64_t(n);
}

static bool compressed(uint32_t f) {
    f &= 0x3F;
    return f >= 0x31 && f <= 0x35;
}
static uint32_t bytes_per_block(uint32_t f) {
    switch (f & 0x3F) {
    case 0x01: case 0x02: return 1;
    case 0x05: case 0x07: case 0x08: case 0x0A: case 0x0B: case 0x0C: return 2;
    case 0x19: case 0x1A: case 0x1B: case 0x0D: case 0x0F: case 0x10: case 0x11: return 4;
    case 0x31: case 0x34: return 8;
    case 0x32: case 0x33: case 0x35: return 16;
    default: return 0;
    }
}

int main() {
    std::string line;
    std::vector<char> file;
    std::string lastPath;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        std::istringstream ss(line);
        std::string in, out;
        uint64_t offset, avail;
        uint32_t fmt, w, h, depth, dim, tm, swizzle;
        if (!(ss >> in >> offset >> avail >> std::hex >> fmt >> std::dec >> w >> h >> depth >> dim >> tm >> std::hex >>
              swizzle >> std::dec >> out)) {
            printf("ERR %s parse\n", line.c_str());
            continue;
        }
        uint32_t level = 0;
        uint64_t mipoffset = 0;
        if (ss >> level) ss >> mipoffset;
        if (level && !mipoffset) {
            printf("ERR %s level %u without mip data\n", in.c_str(), level);
            continue;
        }
        if (in != lastPath) {
            std::ifstream f(in, std::ios::binary);
            file.assign(std::istreambuf_iterator<char>(f), {});
            lastPath = in;
        }
        const uint32_t bpb = bytes_per_block(fmt);
        if (!bpb) {
            printf("ERR %s format %X\n", in.c_str(), fmt);
            continue;
        }
        LatteAddrLib::AddrSurfaceInfo_OUT info{};
        LatteAddrLib::GX2CalculateSurfaceInfo((Latte::E_GX2SURFFMT)fmt, w, h, depth, (Latte::E_DIM)dim,
                                              Latte::MakeGX2TileMode((Latte::E_HWTILEMODE)tm), 0, level, &info);
        const uint64_t surfSize = info.surfSize;
        uint64_t at = offset;  // the level's data in the file
        if (level == 1) at = mipoffset;
        else if (level > 1) {
            uint32_t addr = 0, size = 0;
            sint32 sub = 0;
            LatteAddrLib::CalculateMipAndSliceAddr(uint32_t(offset), uint32_t(mipoffset), (Latte::E_GX2SURFFMT)fmt, w, h,
                                                   depth, (Latte::E_DIM)dim, (Latte::E_HWTILEMODE)tm, swizzle, 0,
                                                   sint32(level), 0, &addr, &size, &sub);
            at = addr;
        }
        const uint64_t limit = level ? mipoffset + avail : offset + avail;
        if (at + surfSize > file.size() || at + surfSize > limit) {
            printf("ERR %s short surfSize %llu avail %llu (level %u)\n", in.c_str(), (unsigned long long)surfSize,
                   (unsigned long long)avail, level);
            continue;
        }
        const uint8_t* src = reinterpret_cast<const uint8_t*>(file.data()) + at;
        const uint64_t hash = fnv(src, size_t(surfSize));
        if (out == "-") {
            printf("OK - %llu %016llx %u %u %u\n", (unsigned long long)surfSize, (unsigned long long)hash, info.pitch,
                   info.hwTileMode, info.bpp);
            continue;
        }
        // decode_level, slow path (pitch and height from the level's surface info)
        const bool comp = compressed(fmt);
        w = std::max(w >> level, 1u);
        h = std::max(h >> level, 1u);
        const uint32_t bw = comp ? (w + 3) / 4 : w, bh = comp ? (h + 3) / 4 : h;
        const uint32_t slices = dim == 2 /*3D*/ ? depth : depth;
        const uint32_t pitch = info.pitch, height = info.height, bpp = bpb * 8;
        const auto htm = (Latte::E_HWTILEMODE)info.hwTileMode;
        const bool linear = htm == Latte::E_HWTILEMODE::TM_LINEAR_GENERAL || htm == Latte::E_HWTILEMODE::TM_LINEAR_ALIGNED;
        const bool macro = Latte::TM_IsMacroTiled(htm);
        const uint32_t pipeSwizzle = (swizzle >> 8) & 1, bankSwizzle = (swizzle >> 9) & 3;
        std::vector<uint8_t> dst(size_t(bw) * bh * slices * bpb);
        for (uint32_t z = 0; z < slices; z++) {
            LatteAddrLib::CachedSurfaceAddrInfo ci;
            if (macro)
                LatteAddrLib::SetupCachedSurfaceAddrInfo(&ci, z, 0, bpp, pitch, height, slices, 1, htm, false, pipeSwizzle,
                                                         bankSwizzle);
            for (uint32_t y = 0; y < bh; y++)
                for (uint32_t x = 0; x < bw; x++) {
                    uint32_t off;
                    if (linear) off = LatteAddrLib::ComputeSurfaceAddrFromCoordLinear(x, y, z, 0, bpp, pitch, height, slices);
                    else if (!macro)
                        off = LatteAddrLib::ComputeSurfaceAddrFromCoordMicroTiled(x, y, z, bpp, pitch, height, htm, false);
                    else off = LatteAddrLib::ComputeSurfaceAddrFromCoordMacroTiledCached(x, y, &ci);
                    if (off + bpb > surfSize) off = 0;  // (never expected; keeps a bad job from reading past the file)
                    memcpy(&dst[((size_t(z) * bh + y) * bw + x) * bpb], src + off, bpb);
                }
        }
        std::ofstream o(out, std::ios::binary);
        o.write(reinterpret_cast<const char*>(dst.data()), std::streamsize(dst.size()));
        printf("OK %s %llu %016llx %u %u %u\n", out.c_str(), (unsigned long long)surfSize, (unsigned long long)hash, pitch,
               info.hwTileMode, info.bpp);
    }
    return 0;
}

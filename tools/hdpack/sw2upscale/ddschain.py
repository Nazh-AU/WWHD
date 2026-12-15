# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (core); code only, no game data.
"""Core (game-agnostic): DDS files with a mip chain made elsewhere (mipchain.py), one PNG per level.
Each level is compressed on its own by texconv (DirectXTex releases; -m 1, DX10 header, GPU BC7 when available) and
the levels' block data are put together under one DX10 header with the level count. Nothing is filtered by texconv,
so the chain is exactly the one given.

encode(items, out_dir, texconv, tmp) with items: dicts name, format (bc7 | bc4 | bc5 | bc1 | rgba8), srgb (0/1),
levels (PNG paths, level 0 first; each holds the texture's own channels) -> writes out_dir/<name>.dds
check(path) -> (dxgi, width, height, levels, ok, why): the header and data size agree with the format's rules
"""
import os
import struct
import subprocess
import tempfile
import time
from collections import defaultdict

DXGI = {("bc7", 0): (98, "BC7_UNORM"), ("bc7", 1): (99, "BC7_UNORM_SRGB"), ("bc4", 0): (80, "BC4_UNORM"),
        ("bc5", 0): (83, "BC5_UNORM"), ("rgba8", 0): (28, "R8G8B8A8_UNORM"), ("rgba8", 1): (29, "R8G8B8A8_UNORM_SRGB"),
        ("bc1", 0): (71, "BC1_UNORM"), ("bc1", 1): (72, "BC1_UNORM_SRGB")}  # bc1: half BC7's size, 1-bit alpha
BLOCK = {98: 16, 99: 16, 80: 8, 83: 16, 71: 8, 72: 8, 77: 16, 78: 16, 28: 0, 29: 0}


def level_bytes(dxgi, w, h):
    b = BLOCK[dxgi]
    return ((w + 3) // 4) * ((h + 3) // 4) * b if b else w * h * 4


def chain_bytes(dxgi, w, h, levels=0):
    """bytes of a chain (levels 0 = down to 1x1)"""
    total, n = 0, 0
    while True:
        total += level_bytes(dxgi, w, h)
        n += 1
        if (levels and n >= levels) or (w == 1 and h == 1):
            return total
        w, h = max(w // 2, 1), max(h // 2, 1)


def header(dxgi, w, h, levels):
    blk = BLOCK[dxgi]
    pitch = level_bytes(dxgi, w, h)
    flags = 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | (0x80000 if blk else 0x8)  # caps|height|width|pixfmt|mipcount|linsize/pitch
    caps = 0x1000 | (0x8 | 0x400000 if levels > 1 else 0)
    hdr = struct.pack("<4s7I44s", b"DDS ", 124, flags, h, w, pitch if blk else w * 4, 0, levels, b"\0" * 44)
    hdr += struct.pack("<2I4s5I", 32, 0x4, b"DX10", 0, 0, 0, 0, 0)  # pixel format: FourCC DX10
    hdr += struct.pack("<5I", caps, 0, 0, 0, 0)
    hdr += struct.pack("<5I", dxgi, 3, 0, 1, 0)  # DX10: format, TEXTURE2D, misc, array 1, misc2
    assert len(hdr) == 148
    return hdr


def read_level0(path):
    """a texconv DDS (DX10 header): -> (dxgi, w, h, data of level 0)"""
    b = open(path, "rb").read()
    if b[:4] != b"DDS " or b[84:88] != b"DX10":
        raise ValueError(f"{path}: not a DX10 DDS")
    h, w = struct.unpack("<II", b[12:20])
    dxgi = struct.unpack("<I", b[128:132])[0]
    n = level_bytes(dxgi, w, h)
    data = b[148:148 + n]
    if len(data) != n:
        raise ValueError(f"{path}: short data ({len(data)} of {n})")
    return dxgi, w, h, data


def encode(items, out_dir, texconv, tmp=None):
    os.makedirs(out_dir, exist_ok=True)
    tmp = tmp or tempfile.mkdtemp(prefix="ddschain_")
    groups = defaultdict(list)
    for it in items:
        groups[(it["format"], int(it["srgb"]))].append(it)
    t0 = time.time()
    for (fmt, srgb), lst in sorted(groups.items()):
        dxgi, name = DXGI[(fmt, srgb)]
        lvdir = os.path.join(tmp, f"{fmt}{srgb}")
        os.makedirs(lvdir, exist_ok=True)
        paths = [p for it in lst for p in it["levels"]]
        for i in range(0, len(paths), 2000):  # (texconv's file list, a few thousand at a time)
            with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False) as fl:
                fl.write("\n".join(paths[i:i + 2000]))
            cmd = [texconv, "-nologo", "-y", "-dx10", "-f", name, "-m", "1", "-o", lvdir, "-flist", fl.name]
            if srgb:
                cmd.append("-srgb")  # sRGB in and out: the bytes unchanged
            p = subprocess.run(cmd, capture_output=True, text=True)
            os.unlink(fl.name)
            bad = [ln for ln in p.stdout.splitlines() if "FAILED" in ln or "ERROR" in ln]
            if p.returncode or bad:
                print(f"  texconv {name}: exit {p.returncode}", *bad[:5], p.stderr[-300:], sep="\n    ")
        done = 0
        for it in lst:
            blobs, size = [], None
            for k, lp in enumerate(it["levels"]):
                lv = os.path.join(lvdir, os.path.splitext(os.path.basename(lp))[0] + ".dds")
                d, w, h, data = read_level0(lv)
                if d != dxgi:
                    raise ValueError(f"{lv}: DXGI {d}, wanted {dxgi}")
                if k == 0:
                    size = (w, h)
                blobs.append(data)
            with open(os.path.join(out_dir, it["name"] + ".dds"), "wb") as f:
                f.write(header(dxgi, size[0], size[1], len(blobs)))
                for d in blobs:
                    f.write(d)
            done += 1
        print(f"  {name:20} {done} textures, {len(paths)} levels ({time.time() - t0:.0f} s)", flush=True)
    return tmp


def open_dds(path):
    """a PIL image of a DDS's level 0. Pillow does not decode some sRGB DX10 formats (BC1_UNORM_SRGB 72): those are
    read as their UNORM twin, the same bytes (the values are what is stored, no sRGB conversion either way)"""
    import io
    from PIL import Image
    data = bytearray(open(path, "rb").read())
    if data[84:88] == b"DX10":
        dxgi = struct.unpack_from("<I", data, 128)[0]
        twin = {72: 71, 75: 74, 78: 77}.get(dxgi)
        if twin:
            struct.pack_into("<I", data, 128, twin)
    return Image.open(io.BytesIO(bytes(data)))


def check(path):
    b = open(path, "rb").read()
    if len(b) < 148 or b[:4] != b"DDS " or b[84:88] != b"DX10":
        return None, 0, 0, 0, False, "header"
    h, w = struct.unpack("<II", b[12:20])
    levels = max(struct.unpack("<I", b[28:32])[0], 1)
    dxgi = struct.unpack("<I", b[128:132])[0]
    want, lw, lh = 0, w, h
    for _ in range(levels):
        want += level_bytes(dxgi, lw, lh)
        lw, lh = max(lw // 2, 1), max(lh // 2, 1)
    ok = len(b) - 148 == want
    return dxgi, w, h, levels, ok, "" if ok else f"data {len(b) - 148} bytes, levels need {want}"

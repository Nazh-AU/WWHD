# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (core); code only, no game data.
"""Core (game-agnostic): a built pack's DDS files decoded back and compared with the originals, every level.

dds_levels(path) -> (dxgi, [RGBA uint8 data arrays, level 0 first]): each level of a DX10 DDS decoded on its own
  (PIL's BCn decoder). BC4 gives R (G, B 0, A 255); BC5 gives R, G (B 0, A 255): the texture's own channel order.
compare(orig, new) -> dict: per visual channel R G B A the mean difference (bias, + = brighter or more opaque) and
  mean absolute difference, 0..255, colour weighed by the original's alpha (what is seen); alpha coverage (share >= 128) of both; "hidden" = the mean colour
  difference where the original is fully transparent (alpha 0) but has colour there that is not flat (a colour the
  game may use without the alpha: a mask in alpha, an additive effect).
flags_of(stats, level) -> short words for what is off: "alpha" (alpha bias over 8 or coverage off by more than 10
  points), "colour" (a channel's bias over 4), "hidden" (the original's own colour under alpha 0 changed by over 24).
The adapter knows where the originals are, their channel selectors and how the pack scales them.
"""
import io
import struct

import numpy as np
from PIL import Image

BLOCK = {71: 8, 72: 8, 80: 8, 81: 8, 83: 16, 84: 16, 98: 16, 99: 16, 77: 16, 78: 16, 74: 16, 75: 16}


def dds_levels(path):
    f = open(path, "rb").read()
    height, width = struct.unpack_from("<II", f, 12)
    mips = max(struct.unpack_from("<I", f, 28)[0], 1)
    cc = f[84:88]
    if cc == b"DX10":
        dxgi, off = struct.unpack_from("<I", f, 128)[0], 148
    else:  # (legacy header: texconv writes BC4/BC5 that way)
        dxgi, off = {b"DXT1": 71, b"DXT5": 77, b"ATI1": 80, b"BC4U": 80, b"ATI2": 83, b"BC5U": 83}[cc], 128
    bb = BLOCK[dxgi]
    hl = off
    out, w, h = [], width, height
    for _ in range(mips):
        size = max((w + 3) // 4, 1) * max((h + 3) // 4, 1) * bb
        hdr = bytearray(f[:hl])
        struct.pack_into("<III", hdr, 12, h, w, size)
        struct.pack_into("<I", hdr, 28, 1)
        a = np.array(Image.open(io.BytesIO(bytes(hdr) + f[off:off + size])))
        d = np.zeros((h, w, 4), np.uint8)
        d[..., 3] = 255
        if a.ndim == 2:
            d[..., 0] = a
        elif a.shape[2] == 3:
            d[..., :3] = a
            if dxgi in (83, 84):
                d[..., 2] = 0
        else:
            d[...] = a
        out.append(d)
        off += size
        if w == 1 and h == 1:
            break
        w, h = max(w // 2, 1), max(h // 2, 1)
    return dxgi, out


def coverage(a):
    return float((a >= 128).mean())


def compare(orig, new):
    o, n = orig.astype(np.float64), new.astype(np.float64)
    d = n - o
    s = {}
    wgt = o[..., 3] / 255.0  # (colour weighed by how visible it is in the original: what the eye gets)
    if wgt.sum() < 1:
        wgt = np.ones_like(wgt)
    for i, c in enumerate("RGBA"):
        w_ = wgt if i < 3 else np.ones_like(wgt)
        s[f"bias_{c}"] = round(float((d[..., i] * w_).sum() / w_.sum()), 2)
        s[f"mad_{c}"] = round(float((np.abs(d[..., i]) * w_).sum() / w_.sum()), 2)
    s["cover_orig"] = round(coverage(orig[..., 3]), 3)
    s["cover_new"] = round(coverage(new[..., 3]), 3)
    hid = orig[..., 3] == 0
    s["hidden"] = ""
    if hid.sum() >= 16:
        hc = o[..., :3][hid]
        if hc.std(0).max() > 8:  # (real colour under the transparency, not a flat fill)
            s["hidden"] = round(float(np.abs(d[..., :3][hid]).mean()), 2)
    return s


def flags_of(s):
    f = []
    if abs(s["bias_A"]) > 8 or abs(s["cover_new"] - s["cover_orig"]) > 0.10:
        f.append("alpha")
    if max(abs(s["bias_R"]), abs(s["bias_G"]), abs(s["bias_B"])) > 4:
        f.append("colour")
    if s["hidden"] != "" and s["hidden"] > 24:
        f.append("hidden")
    return " ".join(f)

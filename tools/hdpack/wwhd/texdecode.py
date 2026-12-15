# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (WWHD adapter); code only, no game data.
"""Detiled GX2 level-0 data (texdump's output) -> RGBA arrays, in the texture's own channel order ("data"), and the
visual image (component selectors applied, as the game's texture view does)."""
import io
import struct

import numpy as np
from PIL import Image


def _ex(v, bits):
    v = v.astype(np.uint32)
    return ((v * 255 + (1 << (bits - 1)) - 1) // ((1 << bits) - 1)).astype(np.uint8)


def _dds(raw, w, h, fourcc):
    bw, bh = (w + 3) // 4 * 4, (h + 3) // 4 * 4
    hdr = struct.pack("<4s7I44s2I4s5I5I", b"DDS ", 124, 0x1 | 0x2 | 0x4 | 0x1000 | 0x80000, bh, bw,
                      len(raw), 0, 1, b"\0" * 44, 32, 0x4, fourcc, 0, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0)
    im = Image.open(io.BytesIO(hdr + raw))
    im.load()
    return np.array(im.convert("RGBA"))[:h, :w]


def decode_data(raw, gx2, w, h):
    """-> H x W x 4 uint8, channels as the format's R, G, B, A (missing: 0, 0, 0, 255 as GX2 reads them)"""
    f = gx2 & 0x3F
    out = np.zeros((h, w, 4), np.uint8)
    out[..., 3] = 255
    if f in (0x31, 0x32, 0x33, 0x34, 0x35):
        fourcc = {0x31: b"DXT1", 0x32: b"DXT3", 0x33: b"DXT5", 0x34: b"ATI1", 0x35: b"ATI2"}[f]
        img = _dds(raw, w, h, fourcc)
        if f == 0x34:  # Pillow gives L
            out[..., 0] = img[..., 0]
        elif f == 0x35:  # Pillow gives R, G, B(=0)
            out[..., 0], out[..., 1] = img[..., 0], img[..., 1]
        else:
            out[:] = img
        return out
    a = np.frombuffer(raw, np.uint8)
    if f == 0x01:
        out[..., 0] = a[:w * h].reshape(h, w)
    elif f == 0x02:  # (formats.cpp Convert::RG4: R in the high nibble)
        v = a[:w * h].reshape(h, w)
        out[..., 0], out[..., 1] = _ex(v >> 4, 4), _ex(v & 15, 4)
    elif f == 0x07:
        v = a[:w * h * 2].reshape(h, w, 2)
        out[..., 0], out[..., 1] = v[..., 0], v[..., 1]
    elif f in (0x08, 0x0A, 0x0B):
        v = np.frombuffer(raw, "<u2")[:w * h].reshape(h, w)
        if f == 0x08:
            out[..., 0], out[..., 1], out[..., 2] = _ex(v & 31, 5), _ex((v >> 5) & 63, 6), _ex((v >> 11) & 31, 5)
        elif f == 0x0A:
            out[..., 0], out[..., 1], out[..., 2] = _ex(v & 31, 5), _ex((v >> 5) & 31, 5), _ex((v >> 10) & 31, 5)
            out[..., 3] = np.where(v >> 15, 255, 0)
        else:
            for c in range(4):
                out[..., c] = _ex((v >> (4 * c)) & 15, 4)
    elif f == 0x1A:
        out[:] = a[:w * h * 4].reshape(h, w, 4)
    elif f == 0x19:
        v = np.frombuffer(raw, "<u4")[:w * h].reshape(h, w)
        for c in range(3):
            out[..., c] = ((v >> (10 * c)) & 1023) >> 2
        out[..., 3] = _ex(v >> 30, 2)
    else:
        raise ValueError(f"GX2 format 0x{gx2:X}")
    return out


def visual(data, sel):
    """apply component selectors (0-3 data R,G,B,A; 4 zero; 5 one)"""
    h, w, _ = data.shape
    out = np.empty((h, w, 4), np.uint8)
    for c, s in enumerate(sel):
        out[..., c] = data[..., s] if s < 4 else (0 if s == 4 else 255)
    return out


def data_from_visual(vis, sel):
    """the inverse of visual() for a replacement: each data channel from the first visual channel that shows it"""
    h, w, _ = vis.shape
    out = np.zeros((h, w, 4), np.uint8)
    out[..., 3] = 255
    for c in range(4):
        for vc, s in enumerate(sel):
            if s == c:
                out[..., c] = vis[..., vc]
                break
    return out

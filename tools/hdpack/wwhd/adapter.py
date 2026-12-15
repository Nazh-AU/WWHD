# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (WWHD adapter); code only, no game data.
"""WWHD adapter: the core's hooks for Wind Waker HD's textures (GX2 formats, component selectors).

A WWHD row (manifest.csv or textures_all.csv) has: format ("BC1_SRGB", "BC4", ...), component_sel (four letters
from RGBA01: what the game's texture view shows in R, G, B, A), width, height, mips.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import texdecode as T  # noqa: E402

SEL = {"R": 0, "G": 1, "B": 2, "A": 3, "0": 4, "1": 5}


def _sel(row):
    return row.get("component_sel") or row.get("sel") or "RGBA"


def pack_image(visual_rgba, row):
    """the upscaled "as seen" image back into the texture's own channel order (the replacement holds the texture's
    own channels: the game's component selectors are applied again by the texture view)"""
    return T.data_from_visual(visual_rgba, tuple(SEL[c] for c in _sel(row)))


def channels(row):
    return len({c for c in _sel(row) if c in "RGBA"})


def gpu_bytes_per_pixel(row):
    f = row["format"].split("_")[0]
    return {"BC1": .5, "BC4": .5, "BC2": 1, "BC3": 1, "BC5": 1, "RGBA8": 4, "RG8": 2, "R8": 1, "RGB565": 2,
            "RGB5A1": 2, "RGBA4": 2, "RGB10A2": 4}.get(f, .5)


def dds_format(row):
    """BC4 for one channel, BC5 for two (both linear), BC7 for colour (sRGB when the original is)"""
    n = channels(row)
    f = row["format"].split("_")[0]
    if f in ("BC4", "R8") or n == 1:
        return "bc4", 0
    if f in ("BC5", "RG8") or n == 2:
        return "bc5", 0
    return "bc7", 1 if "SRGB" in row["format"] else 0

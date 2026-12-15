# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (WWHD adapter, bulk.py), trimmed to what setup uses; code only, no game data.
"""(WWHD adapter) The bulk run's per-texture rules, as the private tooling's bulk.py made the shipped packs:
every 2D texture with model A (realesr-animevideov3, the 5 Dec 2026 bake-off's choice for every category), colour
and alpha apart; then the result's colours matched to the original (7 Dec 2026: model A brightened some textures by
~3%), and the 2D effects keep the original's colour under full transparency."""
import os

import numpy as np
from PIL import Image

from sw2upscale import colourmatch

# model A's NCNN steps per scale (the official files in the realesrgan-ncnn-vulkan release's models folder)
MODEL = "realesr-animevideov3"
STEPS = {2: [("realesr-animevideov3-x2", 2)], 4: [("realesr-animevideov3-x4", 4)]}


def alpha_kind(r):
    """runner's alpha: "colour" when the shown alpha is a channel the colour shows too (e.g. RRRR: one channel)"""
    if r["alpha"] != "yes":
        return "none"
    sel = r["component_sel"]
    return "colour" if sel[3] in "RGBA" and sel[3] in sel[:3] else "own"


def finish(r, scale, raw, final, dump):
    """the model's result -> the pack's input: colours matched to the original (sw2upscale.colourmatch); for the
    2D effects (often additive: colour may count where alpha is 0) the original's colour under full transparency.
    Returns the colour shift before the match."""
    hd = np.array(Image.open(os.path.join(raw, r["hash"] + ".png")).convert("RGBA"))
    o = np.array(Image.open(os.path.join(dump, r["hash"] + ".png")).convert("RGBA"))
    srgb = r["format"].endswith("_SRGB")
    ak = alpha_kind(r)
    before = colourmatch.back_shift(hd, o, scale, srgb) if ak != "colour" else np.zeros(3)
    m = colourmatch.match(hd, o, scale, srgb=srgb, alpha_mode=ak)
    if r["category"] == "2D effects" and ak == "own":
        m = colourmatch.restore_hidden(m, o, scale)
    Image.fromarray(m, "RGBA").save(os.path.join(final, r["hash"] + ".png"), compress_level=1)
    return before

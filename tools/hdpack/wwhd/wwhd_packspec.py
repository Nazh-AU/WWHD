# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (WWHD adapter); code only, no game data.
"""WWHD adapter: which textures go in a pack and how each is encoded (the spec encode.py reads).
Decisions (the owner, 5 Dec 2026): model A everywhere; originals kept (left out of the pack) for
  - noise/pattern textures: opaque, busy (flat_pct < 25, hf > 5), tiling (wrap-around edge step < 1.5x the inner
    step) and at most 512 texels a side (big opaque pictures such as the opening paintings are not patterns);
  - thin strokes on transparency that change colour: alpha, thin_pct < 35 and colour shift > 2.0 (TincleMark kind).
  Fonts are never left out by these rules (one-channel glyph coverage, not colour).
Formats: BC4 when the original holds one channel (BC4, A8/L8/R8 kinds), BC5 for two (BC5, RG/LA kinds), else BC7;
sRGB originals get BC7 sRGB (same bytes, the sRGB view); mips: the original's count plus log2(scale) when it had
mips, else one level.
usage: wwhd_packspec.py <scale> <audit.csv> <spec.csv> [<excluded.csv>]"""
import csv
import math
import os
import sys

import numpy as np
from PIL import Image

from wwhd_paths import UP  # noqa: E402  (the project file's work folder)
ONE = {"BC4", "BC4A", "BC4L", "A8", "L8", "R8"}
TWO = {"BC5", "LA8", "RG8", "LA4", "RG4"}


def tile_step(key):
    im = np.array(Image.open(os.path.join(UP, "dump", key + ".png")).convert("RGB")).astype(np.float32).mean(2)
    inx, iny = np.abs(np.diff(im, axis=1)).mean(), np.abs(np.diff(im, axis=0)).mean()
    wx, wy = np.abs(im[:, 0] - im[:, -1]).mean(), np.abs(im[0] - im[-1]).mean()
    return (wx / max(inx, 1e-3) + wy / max(iny, 1e-3)) / 2


# kept as the original by the owner's choice whatever the rules say (7 Dec 2026: after the colour match the four thin-stroke
# textures passed; HeartBase, MapBossEye and MapIsland_04 went in, SubmarineText's strokes turn lumpy: it stays)
KEEP_ORIGINAL = {"56ab5f5c402304c2": "the owner's choice (SubmarineText, 7 Dec)"}


def leave_out(t, a):
    if t["hash"] in KEEP_ORIGINAL:
        return KEEP_ORIGINAL[t["hash"]]
    if t["category"] == "fonts":
        return None
    w, h = int(t["width"]), int(t["height"])
    if (a["has_alpha"] == "0" and float(a["flat_pct"]) < 25 and float(a["hf"]) > 5 and max(w, h) <= 512
            and tile_step(t["hash"]) < 1.5):
        return "noise/pattern"
    if a["has_alpha"] == "1" and float(a["thin_pct"]) < 35 and float(a["colour_shift"]) > 2.0:
        return "thin strokes, colour shift"
    return None


def main(scale, audit, spec, excluded=None):
    man = {r["hash"]: r for r in csv.DictReader(open(os.path.join(UP, "manifest.csv"), encoding="utf-8"))}
    aud = {r["name"]: r for r in csv.DictReader(open(audit, encoding="utf-8"))}
    out, left = [], []
    for key, t in man.items():
        why = leave_out(t, aud[key])
        if why:
            left.append(dict(hash=key, name=t["name"], category=t["category"], size=f"{t['width']}x{t['height']}",
                             format=t["format"], reason=why, psnr=aud[key]["psnr_colour"],
                             colour_shift=aud[key]["colour_shift"]))
            continue
        f = t["format"]
        fmt = "bc4" if f in ONE else "bc5" if f in TWO else "bc7"
        srgb = int(f.endswith("_SRGB") and fmt == "bc7")
        mips = int(t["mips"])
        mips = mips + int(math.log2(scale)) if mips > 1 else 1
        out.append(dict(name=key, format=fmt, srgb=srgb, mips=mips))
    with open(spec, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=["name", "format", "srgb", "mips"])
        w.writeheader()
        w.writerows(out)
    if excluded:
        with open(excluded, "w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, fieldnames=list(left[0].keys()))
            w.writeheader()
            w.writerows(sorted(left, key=lambda r: (r["reason"], r["name"])))
    print(f"{len(out)} in the pack, {len(left)} left as the original -> {spec}")
    for r in sorted(left, key=lambda r: (r["reason"], r["name"])):
        print(f"  {r['reason']:28} {r['name']:28} {r['category']:12} {r['size']:9} {r['format']}")


if __name__ == "__main__":
    main(int(sys.argv[1]), sys.argv[2], sys.argv[3], sys.argv[4] if len(sys.argv) > 4 else None)

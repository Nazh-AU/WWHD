# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (WWHD adapter); code only, no game data.
"""WWHD: every texture of a built pack decoded back and compared with the game's original (sw2upscale.packcheck).

usage: wwhd_packcheck.py 2d <pack dir> <out.csv>       (the 2D art: originals dump/<key>.png, manifest.csv)
       wwhd_packcheck.py outset <pack dir> <out.csv>   (world textures: outset/origmips/<key>_L<n>.png, outset/manifest.csv)
       wwhd_packcheck.py world <pack dir> <out.csv>    (the whole game's world textures: the same under world/)
Each original level is compared with the DDS level of the same size (L + log2(scale)), "as seen" (the texture's
channel selectors applied to both). Prints the flagged textures by kind; the csv has every level.
"""
import csv
import os
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(os.path.dirname(HERE)))
import texdecode as T  # noqa: E402
from wwhd_paths import UP  # noqa: E402
from sw2upscale import colourmatch as CM  # noqa: E402
from sw2upscale import packcheck as PC  # noqa: E402

SEL = {"R": 0, "G": 1, "B": 2, "A": 3, "0": 4, "1": 5}


def originals(kind):
    """key -> (name, sel string, alpha kind, srgb, [original level paths])"""
    out = {}
    if kind == "2d":
        for r in csv.DictReader(open(os.path.join(UP, "manifest.csv"), encoding="utf-8")):
            out[r["hash"]] = (r["name"], r["component_sel"], r["alpha"], r["format"].endswith("_SRGB"),
                              [os.path.join(UP, "dump", r["hash"] + ".png")])
    else:
        d = "world" if kind == "world" else "outset"
        for r in csv.DictReader(open(os.path.join(UP, d, "manifest.csv"), encoding="utf-8")):
            if r["excluded"]:
                continue
            n = int(r["levels_ok"] or 1)
            out[r["key"]] = (r["name"], r["sel"], r["alpha"], r["srgb"] == "1",
                             [os.path.join(UP, d, "origmips", f"{r['key']}_L{L}.png") for L in range(n)])
    return out


def main(kind, pack, out_csv):
    orig = originals(kind)
    rows, flagged = [], {}
    for fn in sorted(os.listdir(pack)):
        if not fn.endswith(".dds"):
            continue
        key = fn[:-4]
        if key not in orig:
            rows.append(dict(key=key, note="not in the manifest"))
            continue
        name, sels, akind, srgb, paths = orig[key]
        sel = tuple(SEL[c] for c in sels)
        dxgi, lv = PC.dds_levels(os.path.join(pack, fn))
        o0 = np.array(Image.open(paths[0]).convert("RGBA"))
        sc = lv[0].shape[1] // o0.shape[1]
        sh = int(round(np.log2(sc))) if sc > 1 else 0
        for L, p in enumerate(paths):
            if not os.path.exists(p):
                continue
            o = np.array(Image.open(p).convert("RGBA"))
            if L + sh < len(lv):
                n = T.visual(lv[L + sh], sel)
            elif L == 0:  # (no level of that size in the DDS: level 0 box-reduced, sRGB colour in linear light)
                v = T.visual(lv[0], sel).astype(np.float64)
                k = 2 ** sh
                if srgb:
                    v[..., :3] = CM._to_lin(v[..., :3]) * 255.0
                b = CM.box_down(v, k)
                if srgb:
                    b[..., :3] = CM._to_srgb(b[..., :3] / 255.0)
                n = np.clip(np.round(b), 0, 255).astype(np.uint8)
            else:
                continue
            if n.shape != o.shape:
                rows.append(dict(key=key, name=name, level=L, note=f"size {n.shape} vs {o.shape}"))
                continue
            s = PC.compare(o, n)
            f = PC.flags_of(s) if min(o.shape[:2]) >= 8 else ""  # (levels under 8x8: a few texels, noise)
            rows.append(dict(key=key, name=name, sel=sels, alpha=akind, dxgi=dxgi, level=L,
                             size=f"{o.shape[1]}x{o.shape[0]}", flags=f, **s))
            for w in f.split():
                flagged.setdefault(w, {}).setdefault(key, (name, sels, akind, L, s))
    fields = ["key", "name", "sel", "alpha", "dxgi", "level", "size", "flags"] + \
        [f"{p}_{c}" for c in "RGBA" for p in ("bias", "mad")] + ["cover_orig", "cover_new", "hidden", "note"]
    with open(out_csv, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        w.writerows({k: r.get(k, "") for k in fields} for r in rows)
    keys = {r["key"] for r in rows}
    print(f"{kind} {pack}: {len(keys)} textures, {len(rows)} levels -> {out_csv}")
    for w in ("alpha", "colour", "hidden"):
        d = flagged.get(w, {})
        print(f"  {w}: {len(d)} textures")
        for k, (name, sels, akind, L, s) in sorted(d.items(), key=lambda x: -abs(x[1][4]["bias_A"]))[:12]:
            print(f"    {k} {name} sel {sels} alpha {akind} L{L}: bias RGBA {s['bias_R']} {s['bias_G']} {s['bias_B']} "
                  f"{s['bias_A']}, cover {s['cover_orig']} -> {s['cover_new']}, hidden {s['hidden']}")
    return flagged


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], sys.argv[3])

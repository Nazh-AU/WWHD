# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (core); code only, no game data.
"""Core (game-agnostic): the automatic checks (checks.py) run over a whole set, plus two shape measures used to decide
which textures are better left as they are.
usage: audit.py <originals dir> <upscaled dir> <scale> <out.csv>
Both dirs hold <name>.png RGBA "as seen"; every name in the upscaled dir that has an original is checked.
Columns: bake.check_one's scores, and
  flat_pct    share of visible texels whose 3x3 neighbourhood is flat in the original (local std < 2)
  hf          mean high-frequency energy of the original (|lum - 3x3 box blur|) over visible texels
  thin_pct    share of visible texels (alpha > 128) that survive a 3x3 erosion (low: thin strokes); 100 when opaque
  has_alpha   any texel below 255"""
import csv
import os
import sys
from concurrent.futures import ProcessPoolExecutor

import numpy as np
from PIL import Image

from sw2upscale import checks as bake


def shape(orig):
    a = orig[..., 3]
    vis = a > 128
    lo = bake.lum(orig[..., :3].astype(np.float32))
    flat = bake.local_std(lo, 1) < 2.0
    p = np.pad(lo, 1, mode="edge")
    blur = sum(p[dy:dy + lo.shape[0], dx:dx + lo.shape[1]] for dy in range(3) for dx in range(3)) / 9
    hf = np.abs(lo - blur)
    n = max(int(vis.sum()), 1)
    er = vis.copy()
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            er &= np.roll(np.roll(vis, dy, 0), dx, 1)
    has_alpha = bool((a < 255).any())
    return dict(flat_pct=round(100 * float((flat & vis).sum()) / n, 1), hf=round(float(hf[vis].mean()) if vis.any() else 0, 2),
                thin_pct=round(100 * float(er.sum()) / n, 1) if has_alpha else 100.0, has_alpha=int(has_alpha))


def one(args):
    name, odir, hdir, scale = args
    orig = np.array(Image.open(os.path.join(odir, name + ".png")).convert("RGBA"))
    hd = np.array(Image.open(os.path.join(hdir, name + ".png")).convert("RGBA"))
    r = dict(name=name)
    r.update(bake.check_one(orig, hd, scale))
    r.update(shape(orig))
    return r


def main(odir, hdir, scale, out):
    names = sorted(os.path.splitext(f)[0] for f in os.listdir(hdir) if f.endswith(".png")
                   and os.path.exists(os.path.join(odir, f)))
    with ProcessPoolExecutor() as ex:
        rows = list(ex.map(one, [(n, odir, hdir, scale) for n in names], chunksize=8))
    with open(out, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)
    print(f"{len(rows)} checked -> {out}")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4])

# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (core); code only, no game data.
"""Core (game-agnostic): build a pack folder from upscaled images.

Each "as seen" RGBA PNG (<key>.png) is put back into the game's own channel order by the adapter's pack_image hook
(e.g. a two-channel map: R = luminance, G = alpha) and written as <key>.png into the pack folder; encode.py or
ddschain.py then makes DDS files from it. Without the hook the image is copied as it is.

build(rows, src, dst, pack_image=None) -> count; rows: {key: the adapter's row for that texture}
usage: pack.py <folder of upscaled <key>.png> <pack folder> --project P   (rows: the work folder's manifest.csv,
       keyed by its "key" or "hash" column)
"""
import csv
import os
import sys

import numpy as np
from PIL import Image

Image.MAX_IMAGE_PIXELS = None


def build(rows, src, dst, pack_image=None):
    os.makedirs(dst, exist_ok=True)
    n = 0
    for f in sorted(os.listdir(src)):
        if not f.endswith(".png"):
            continue
        key = f[:-4]
        row = rows.get(key)
        if row is None:
            continue
        vis = np.array(Image.open(os.path.join(src, f)).convert("RGBA"))
        out = pack_image(vis, row) if pack_image else vis
        Image.fromarray(out.astype(np.uint8), "RGBA").save(os.path.join(dst, f))
        n += 1
    return n


if __name__ == "__main__":
    from sw2upscale.project import find_project
    P = find_project()
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    man = list(csv.DictReader(open(P.at("manifest.csv"), encoding="utf-8")))
    col = "key" if man and "key" in man[0] else "hash"
    n = build({r[col]: r for r in man}, sys.argv[1], sys.argv[2], P.hook("pack_image"))
    print(f"{n} images -> {sys.argv[2]}")

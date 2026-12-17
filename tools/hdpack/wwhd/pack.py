# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (WWHD adapter); code only, no game data.
"""Make an SD-card pack from upscaled images: each "as seen" RGBA PNG (named <key>.png) is put back into the texture's
own channel order (manifest.csv component_sel; e.g. a BC5 luminance/alpha map: R = luminance, G = alpha) and written
as <key>.png into the pack folder (copy that folder to sdmc:/switch/wwhd/hd2d/). Local only: the pack is derived from
the game files.
usage: pack.py <folder of upscaled <key>.png> <pack folder>"""
import csv
import os
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(__file__))
import texdecode as T  # noqa: E402

from wwhd_paths import UP  # noqa: E402  (the project file's work folder)
SEL = {"R": 0, "G": 1, "B": 2, "A": 3, "0": 4, "1": 5}


def main(src, dst):
    rows = {r["hash"]: r for r in csv.DictReader(open(os.path.join(UP, "manifest.csv"), encoding="utf-8"))}
    os.makedirs(dst, exist_ok=True)
    n = skipped = 0
    for f in sorted(os.listdir(src)):
        key, ext = os.path.splitext(f)
        if ext.lower() != ".png" or key not in rows:
            skipped += 1
            continue
        r = rows[key]
        sel = tuple(SEL[c] for c in r["component_sel"])
        vis = np.array(Image.open(os.path.join(src, f)).convert("RGBA"))
        w, h = int(r["width"]), int(r["height"])
        if vis.shape[1] % w or vis.shape[0] % h or vis.shape[1] // w != vis.shape[0] // h:
            print(f"  {key}: {vis.shape[1]}x{vis.shape[0]} is not a whole multiple of {w}x{h}: skipped")
            skipped += 1
            continue
        data = T.data_from_visual(vis, sel)
        Image.fromarray(data, "RGBA").save(os.path.join(dst, key + ".png"), compress_level=1)
        n += 1
    print(f"{n} replacements written to {dst} ({skipped} skipped)")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])

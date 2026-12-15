# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (core); code only, no game data.
"""Core (game-agnostic): run an upscaling model over a set of "as seen" RGBA images, colour and alpha apart.

upscale(items, steps, scale, out_dir, work_dir, backend) with
  items: dicts name, path (RGBA PNG), pad ("edge" | "wrap": a texture that tiles is padded with its own opposite
         edge, so the model sees the neighbours it really has and the tile stays seamless), alpha ("none" | "own":
         upscaled on its own as grey | "colour": the visual alpha shows the same data channel as the colour, taken
         from the colour result)
  steps: [(model name, model scale), ...] run in sequence; the result is box-reduced to `scale`
  backend: an object with run(model, src_dir, dst_dir, model_scale) (backends.py: NcnnBackend now, a CUDA worker later)
-> writes out_dir/<name>.png (RGBA, `scale` times the input)
Colour under fully transparent texels is spread from the visible ones first (bleed), so the model sees no black;
not when alpha is "colour" (the colour IS the data the alpha shows: spreading it would fill the transparent parts,
e.g. a one-channel water or highlight map turned opaque, 7 Dec 2026).
"""
import os
import shutil
import time

import numpy as np
from PIL import Image

PAD = 8
Image.MAX_IMAGE_PIXELS = None


def bleed(rgba, iters=24):
    rgb = rgba[..., :3].astype(np.float32)
    known = rgba[..., 3] > 0
    if known.all() or not known.any():
        return rgba[..., :3].copy()
    acc = rgb * known[..., None]
    k = known.astype(np.float32)
    for _ in range(iters):
        if k.min() > 0:
            break
        s = np.zeros_like(acc)
        n = np.zeros_like(k)
        for dy, dx in ((0, 1), (0, -1), (1, 0), (-1, 0), (1, 1), (1, -1), (-1, 1), (-1, -1)):
            s += np.roll(np.roll(acc, dy, 0), dx, 1)
            n += np.roll(np.roll(k, dy, 0), dx, 1)
        fill = (k == 0) & (n > 0)
        acc[fill] = s[fill] / n[fill][:, None]
        k = np.where(fill, 1.0, k)
    acc[k == 0] = rgb[known].mean(0)
    return np.clip(acc, 0, 255).astype(np.uint8)


def pad(a, mode):
    p = min(PAD, a.shape[0], a.shape[1]) if mode == "wrap" else PAD  # (wrap cannot pad more than the image)
    return np.pad(a, ((p, p), (p, p), (0, 0)), mode="wrap" if mode == "wrap" else "edge"), p


def tiles(rgb, limit=1.5):
    """True when the image's opposite edges continue each other about as smoothly as its inner texels do"""
    im = rgb.astype(np.float32).mean(2)
    if min(im.shape) < 4:
        return False
    inx, iny = np.abs(np.diff(im, axis=1)).mean(), np.abs(np.diff(im, axis=0)).mean()
    wx, wy = np.abs(im[:, 0] - im[:, -1]).mean(), np.abs(im[0] - im[-1]).mean()
    return (wx / max(inx, 1e-3) + wy / max(iny, 1e-3)) / 2 < limit


def upscale(items, steps, scale, out_dir, work_dir, backend, log=print):
    t0 = time.time()
    shutil.rmtree(work_dir, ignore_errors=True)
    src = os.path.join(work_dir, "0")
    os.makedirs(src)
    os.makedirs(out_dir, exist_ok=True)
    pads = {}
    for it in items:
        im = np.array(Image.open(it["path"]).convert("RGBA"))
        col, p = pad(im[..., :3].copy() if it["alpha"] == "colour" else bleed(im), it["pad"])
        pads[it["name"]] = (p, im.shape[1], im.shape[0])
        Image.fromarray(col, "RGB").save(os.path.join(src, it["name"] + "_c.png"), compress_level=1)
        if it["alpha"] == "own":
            al, _ = pad(im[..., 3:4].repeat(3, 2), it["pad"])
            Image.fromarray(al, "RGB").save(os.path.join(src, it["name"] + "_a.png"), compress_level=1)
    cur, total = src, 1
    for i, (model, mscale) in enumerate(steps):
        nxt = os.path.join(work_dir, str(i + 1))
        backend.run(model, cur, nxt, mscale)
        cur, total = nxt, total * mscale
    reduce = total // scale
    for it in items:
        p, w, h = pads[it["name"]]

        def get(suf):
            path = os.path.join(cur, it["name"] + suf + ".png")
            if not os.path.exists(path):
                return None
            im = Image.open(path).convert("RGB")
            if reduce > 1:
                im = im.reduce(reduce)  # (box filter: no ringing)
            c = p * scale
            return np.array(im)[c:c + h * scale, c:c + w * scale]
        col = get("_c")
        if col is None:
            raise RuntimeError(f"{it['name']}: the model gave no result")
        if it["alpha"] == "own":
            alpha = get("_a").mean(2).round().astype(np.uint8)
        elif it["alpha"] == "colour":
            alpha = col.mean(2).round().astype(np.uint8)
        else:
            alpha = np.full(col.shape[:2], 255, np.uint8)
        Image.fromarray(np.dstack([col, alpha]), "RGBA").save(os.path.join(out_dir, it["name"] + ".png"),
                                                            compress_level=1)
    shutil.rmtree(work_dir, ignore_errors=True)
    log(f"  {len(items)} images at {scale}x with {'+'.join(m for m, _ in steps)} ({time.time() - t0:.0f} s)")

# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (core); code only, no game data.
"""Core (game-agnostic): mip chains for upscaled textures, made to look like the original's own chain at a distance.

build(level0, srgb, cutout, orig_levels=None, scale=1, splice_from=None) -> [RGBA uint8 arrays, level 0 first]
  - Each level halves (floor, at least 1) with a 2x2 box (an odd edge repeats its last texel, as a runtime's
    PNG path does), down to 1x1. Colour is filtered in linear light when the texture is sRGB; alpha always straight.
  - cutout (alpha-tested textures: leaves, grass, fences): each level's alpha is remapped (0 and 255 fixed) so the
    share of texels above the test (128) matches the original's own level of the same size (orig_levels; scale = how much bigger level 0 is
    than the original's), or the original's level 0 above that size. Without this, a plain box filter thins alpha-
    tested foliage at a distance; with it the far look follows the original's (whatever its own mips did).
  - splice_from = k: the original's levels k and below are used as they are (its chain is "custom": its level k is
    not a plain reduction of the level above, e.g. painted distance colours). Levels of the same size come from it.
custom_from(orig_levels, srgb) -> the first level index of the original that is not a plain reduction of the level
above (PSNR < 22 dB against a box reduction, levels of 16 texels or more; checked 6 Dec on Outset: plain chains of
BC1/BC3 textures land at 25-50 dB, lower on small levels from compression noise), or None.
"""
import numpy as np

COVER_REF = 128


def _to_lin(c):
    c = c / 255.0
    return np.where(c > 0.04045, ((c + 0.055) / 1.055) ** 2.4, c / 12.92)


def _to_srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c > 0.0031308, 1.055 * np.power(c, 1 / 2.4) - 0.055, c * 12.92) * 255.0


def half(a, srgb):
    """one level down: 2x2 box, floor size; float in, float out (0..255 space, colour in sRGB space if srgb)"""
    h, w = a.shape[:2]
    nh, nw = max(h // 2, 1), max(w // 2, 1)
    ys0 = np.minimum(np.arange(nh) * 2, h - 1)
    ys1 = np.minimum(np.arange(nh) * 2 + 1, h - 1)
    xs0 = np.minimum(np.arange(nw) * 2, w - 1)
    xs1 = np.minimum(np.arange(nw) * 2 + 1, w - 1)
    src = a.copy()
    if srgb:
        src[..., :3] = _to_lin(src[..., :3])
    out = (src[ys0][:, xs0] + src[ys0][:, xs1] + src[ys1][:, xs0] + src[ys1][:, xs1]) / 4
    if srgb:
        out[..., :3] = _to_srgb(out[..., :3])
    return out


def coverage(alpha):
    return float((alpha >= COVER_REF).mean())


def fit_coverage(alpha, target):
    """move alpha's test point so that the share >= COVER_REF matches target, with 0 and 255 kept where they are:
    the alpha value t that splits off `target` of the texels is remapped to COVER_REF, linearly on each side
    ([0, t] -> [0, 128], [t, 255] -> [128, 255]). Unchanged when the share already matches (to one texel).
    (7 Dec 2026: before, alpha was multiplied: a mostly opaque cut-out sank to ~130 at every level below the top,
    and making a level thinner turned its solid texels see-through, e.g. alpha 255 -> 163; the game blends some
    alpha-tested textures too, so those showed as half transparent at a distance.)"""
    if target <= 0 or alpha.max() <= 0:
        return alpha
    a = alpha.astype(np.float64)
    if abs(coverage(a) - target) <= 1.0 / a.size + 1e-9:
        return alpha
    flat = np.sort(a.ravel())[::-1]
    k = min(max(int(round(target * flat.size)), 1), flat.size)
    t = float(np.clip(flat[k - 1], 1.0, 254.0))
    if abs(t - COVER_REF) < 1e-6:
        return alpha
    lo = a * (COVER_REF / t)
    hi = COVER_REF + (a - t) * ((255.0 - COVER_REF) / (255.0 - t))
    return np.clip(np.where(a < t, lo, hi), 0, 255)


def levels_count(w, h):
    n = 1
    while w > 1 or h > 1:
        w, h = max(w // 2, 1), max(h // 2, 1)
        n += 1
    return n


def build(level0, srgb, cutout=False, orig_levels=None, scale=1, splice_from=None):
    shift = int(round(np.log2(scale))) if scale > 1 else 0
    cur = level0.astype(np.float64)
    out = [level0.copy()]
    h, w = level0.shape[:2]
    n = levels_count(w, h)
    for lvl in range(1, n):
        cur = half(cur, srgb)
        ok = orig_levels is not None and lvl - shift >= 0 and lvl - shift < len(orig_levels)
        o = orig_levels[lvl - shift] if ok else None
        if o is not None and o.shape[:2] != cur.shape[:2]:
            o = None  # (sizes that do not line up: no reference)
        if splice_from is not None and o is not None and lvl - shift >= splice_from:
            cur = o.astype(np.float64)
            out.append(o.copy())
            continue
        lv = cur.copy()
        if cutout:
            ref = o if o is not None else (orig_levels[0] if orig_levels is not None else level0)
            lv[..., 3] = fit_coverage(lv[..., 3], coverage(ref[..., 3]))
        out.append(np.clip(np.round(lv), 0, 255).astype(np.uint8))
    return out


def psnr_rgba(a, b):
    a, b = a.astype(np.float64), b.astype(np.float64)
    wgt = np.maximum(a[..., 3], b[..., 3]) / 255.0
    err = ((a[..., :3] - b[..., :3]) ** 2).mean(-1)
    mse = (err * wgt).sum() / max(wgt.sum(), 1e-6) * 0.75 + ((a[..., 3] - b[..., 3]) ** 2).mean() * 0.25
    return 99.0 if mse < 1e-9 else float(10 * np.log10(255 ** 2 / mse))


def custom_from(orig_levels, srgb, limit=22.0, check=2):
    """first original level (1..) that is not a plain reduction of the one above, or None; checks the first `check`"""
    for k in range(1, min(len(orig_levels), check + 1)):
        a, b = orig_levels[k - 1], orig_levels[k]
        if min(b.shape[:2]) < 16:  # (small levels: BC1/BC3 noise outweighs any difference)
            break
        red = np.clip(np.round(half(a.astype(np.float64), srgb)), 0, 255).astype(np.uint8)
        if red.shape != b.shape:
            return k
        if psnr_rgba(red, b) < limit:
            return k
    return None

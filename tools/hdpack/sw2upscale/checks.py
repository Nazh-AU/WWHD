# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (core); code only, no game data.
"""Core (game-agnostic): the automatic checks of an upscaled texture against its original.

check_one(orig, hd, scale) -> dict of scores; orig and hd are RGBA uint8 arrays "as seen" (the game's channel
selectors applied), hd `scale` times the size of orig.
  psnr_colour   the result box-reduced back to the original's size vs the original (colour, weighted by alpha)
  psnr_alpha    the same for alpha
  colour_shift  average colour shift (delta E 1976) of the reduced result
  de95          95th percentile delta E (visible texels)
  invented      local contrast the result adds in areas that are flat in the original (vs a plain bicubic resize)
  halo          mean luminance difference at semi-transparent edges vs a plain resize; halo_dark_pct /
                halo_light_pct: share of edge texels darker / lighter by more than 24; stray_alpha_pct: alpha where
                the original (grown by one texel) has none
  flags         drift (psnr_colour < 26), colour shift (> 2.0), invented detail (> 1.5), halo, alpha drift
                (psnr_alpha < 26 with transparency)
Note: the alpha checks assume alpha is coverage. A texture whose "alpha" is a data channel (a one-channel mask or
specular map shown through its alpha) gets halo / alpha drift flags that mean little: read them with the format.
"""
import numpy as np
from PIL import Image

from sw2upscale.runner import bleed

Image.MAX_IMAGE_PIXELS = None


def lum(rgb):
    return rgb[..., 0] * 0.2126 + rgb[..., 1] * 0.7152 + rgb[..., 2] * 0.0722


def to_lab(rgb):
    c = rgb / 255.0
    c = np.where(c > 0.04045, ((c + 0.055) / 1.055) ** 2.4, c / 12.92)
    m = np.array([[0.4124, 0.3576, 0.1805], [0.2126, 0.7152, 0.0722], [0.0193, 0.1192, 0.9505]])
    xyz = c @ m.T / np.array([0.95047, 1.0, 1.08883])
    f = np.where(xyz > 0.008856, np.cbrt(xyz), 7.787 * xyz + 16 / 116)
    return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]), 200 * (f[..., 1] - f[..., 2])], -1)


def local_std(x, r=2):
    """standard deviation in a (2r+1)^2 window (summed-area tables)"""
    k = 2 * r + 1
    p = np.pad(x.astype(np.float64), r, mode="edge")

    def box(a):
        c = np.cumsum(np.cumsum(np.pad(a, ((1, 0), (1, 0))), 0), 1)
        return (c[k:, k:] - c[:-k, k:] - c[k:, :-k] + c[:-k, :-k]) / (k * k)
    m = box(p)
    v = box(p * p) - m * m
    return np.sqrt(np.maximum(v, 0)).astype(np.float32)


def check_one(orig, hd, scale):
    """orig, hd: RGBA uint8 (as seen). -> dict of scores"""
    o = orig.astype(np.float32)
    h_ = hd.astype(np.float32)
    H, W = orig.shape[:2]
    down = np.array(Image.fromarray(hd, "RGBA").reduce(scale)).astype(np.float32)[:H, :W]
    wgt = (o[..., 3] / 255.0)  # colour matters where it is visible
    wsum = max(wgt.sum(), 1e-6)
    # 1. scaled back down vs the original
    err = ((down[..., :3] - o[..., :3]) ** 2).mean(-1)
    mse_c = (err * wgt).sum() / wsum
    psnr_c = 99.0 if mse_c < 1e-9 else 10 * np.log10(255 ** 2 / mse_c)
    mse_a = ((down[..., 3] - o[..., 3]) ** 2).mean()
    psnr_a = 99.0 if mse_a < 1e-9 else 10 * np.log10(255 ** 2 / mse_a)
    lab_o, lab_d = to_lab(o[..., :3]), to_lab(down[..., :3])
    mean_o = (lab_o * wgt[..., None]).sum((0, 1)) / wsum
    mean_d = (lab_d * wgt[..., None]).sum((0, 1)) / wsum
    shift = float(np.linalg.norm(mean_o - mean_d))
    de = np.linalg.norm(lab_o - lab_d, axis=-1)
    de95 = float(np.percentile(de[wgt > 0.5], 95)) if (wgt > 0.5).any() else 0.0
    # 2. invented detail: texture in areas that are flat in the original (local contrast, HD vs a plain resize of the
    #    original, its colour spread under transparent texels as the models got it)
    ref = np.array(Image.fromarray(np.dstack([bleed(orig), orig[..., 3]]), "RGBA").resize((W * scale, H * scale),
                                                                                        Image.BICUBIC)).astype(np.float32)
    lo, lh = lum(o[..., :3]), lum(h_[..., :3])
    flat_o = local_std(lo, 1) < 2.0
    flat = np.kron(flat_o, np.ones((scale, scale), bool))[:lh.shape[0], :lh.shape[1]]
    vis = np.kron(o[..., 3] > 128, np.ones((scale, scale), bool))[:lh.shape[0], :lh.shape[1]]
    m = flat & vis
    if m.sum() > 16:
        invented = float(local_std(lh, scale)[m].mean() - local_std(lum(ref[..., :3]), scale)[m].mean())
    else:
        invented = 0.0
    # 3. halos at alpha edges, and alpha where the original has none
    ah = h_[..., 3] / 255.0
    edge = (ah > 0.05) & (ah < 0.95)
    if edge.sum() > 8 and (orig[..., 3] < 255).any():
        dl = lum(h_[..., :3]) - lum(ref[..., :3])
        halo = float(np.abs(dl[edge]).mean())
        halo_dark = float((dl[edge] < -24).mean() * 100)
        halo_light = float((dl[edge] > 24).mean() * 100)
        grown = o[..., 3] > 0
        for dy, dx in ((0, 1), (0, -1), (1, 0), (-1, 0), (1, 1), (1, -1), (-1, 1), (-1, -1)):
            grown = grown | np.roll(np.roll(o[..., 3] > 0, dy, 0), dx, 1)
        grown = np.kron(grown, np.ones((scale, scale), bool))[:ah.shape[0], :ah.shape[1]]
        stray = float(((ah > 0.1) & ~grown).mean() * 100)
    else:
        halo = halo_dark = halo_light = stray = 0.0
    flags = []
    if psnr_c < 26:
        flags.append("drift")
    if shift > 2.0:
        flags.append("colour shift")
    if invented > 1.5:
        flags.append("invented detail")
    if halo_dark > 5 or halo_light > 5 or stray > 0.5:
        flags.append("halo")
    if psnr_a < 26 and (orig[..., 3] < 255).any():
        flags.append("alpha drift")
    return dict(psnr_colour=round(float(psnr_c), 1), psnr_alpha=round(float(psnr_a), 1), colour_shift=round(shift, 2),
                de95=round(de95, 1), invented=round(invented, 2), halo=round(halo, 1), halo_dark_pct=round(halo_dark, 1),
                halo_light_pct=round(halo_light, 1), stray_alpha_pct=round(stray, 2), flags=", ".join(flags))

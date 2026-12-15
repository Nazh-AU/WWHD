# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (core); code only, no game data.
"""Core (game-agnostic): keep an upscaled texture's colours the original's.

match(hd, orig, scale, srgb=False, alpha_mode="own", wrap=False, sigma=2.0) -> RGBA uint8
  The result is box-reduced back to the original's size and compared with the original; the difference, smoothed
  (a Gaussian of `sigma` original texels, weighted by the original's visible texels) and enlarged again (bilinear), is
  added to the result. Broad colour and brightness shifts the model brought in go (e.g. model A's ~3% brighter
  ground), while the detail it drew stays: the correction has no fine structure (sigma 2 also keeps the original's
  4x4 block-compression pattern out of it). sRGB textures are corrected in linear light. Colour channels only;
  alpha_mode "colour" (the visible alpha shows the same data as the colour, e.g. a one-channel map) takes the
  corrected colour as its alpha too; other alpha is left as it is.
restore_hidden(hd, orig, scale) -> RGBA uint8
  Where the result is fully transparent, its colour becomes the original's (nearest texel). For textures whose colour
  may count where alpha is 0 (additive effects, a mask in alpha): what the model drew there, or the colour spread
  under the transparency before upscaling (runner.bleed), never reaches the screen. The adapter chooses which
  textures (WWHD: the 2D effects and the world textures that blend; not alpha-tested ones, not the HUD).
back_shift(hd, orig, scale, srgb=False) -> mean colour difference of the box-reduced result vs the original (0..255
  space, visible texels), for reports.
"""
import numpy as np


def _to_lin(c):
    c = c / 255.0
    return np.where(c > 0.04045, ((c + 0.055) / 1.055) ** 2.4, c / 12.92)


def _to_srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c > 0.0031308, 1.055 * np.power(c, 1 / 2.4) - 0.055, c * 12.92) * 255.0


def box_down(a, s):
    """(H*s, W*s, C) float -> (H, W, C): the mean of each s x s block"""
    if s == 1:
        return a.astype(np.float64)
    h, w = a.shape[0] // s, a.shape[1] // s
    return a[:h * s, :w * s].astype(np.float64).reshape(h, s, w, s, -1).mean((1, 3))


def _shift(a, d, axis, wrap):
    """a shifted by d texels along axis (edge texels repeat, or wrap)"""
    if d == 0:
        return a
    if wrap:
        return np.roll(a, d, axis)
    n = a.shape[axis]
    idx = np.clip(np.arange(n) - d, 0, n - 1)
    return np.take(a, idx, axis=axis)


def gauss(a, sigma, wrap=False):
    """separable Gaussian blur of a (H, W, C) float array"""
    if sigma <= 0:
        return a
    r = int(np.ceil(3 * sigma))
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2)
    k /= k.sum()
    out = a
    for axis in (0, 1):
        acc = np.zeros_like(out)
        for i, wgt in enumerate(k):
            acc += wgt * _shift(out, i - r, axis, wrap)
        out = acc
    return out


def upsample(a, s, wrap=False):
    """(H, W, C) -> (H*s, W*s, C), bilinear between texel centres"""
    if s == 1:
        return a
    out = a
    for axis in (0, 1):
        n = out.shape[axis]
        u = (np.arange(n * s) + 0.5) / s - 0.5
        i0 = np.floor(u).astype(int)
        f = u - i0
        i1 = i0 + 1
        if wrap:
            i0, i1 = i0 % n, i1 % n
        else:
            i0, i1 = np.clip(i0, 0, n - 1), np.clip(i1, 0, n - 1)
        shape = [1, 1, 1]
        shape[axis] = n * s
        f = f.reshape(shape)
        out = np.take(out, i0, axis=axis) * (1 - f) + np.take(out, i1, axis=axis) * f
    return out


def _visible(orig, alpha_mode):
    if alpha_mode in ("none", "colour"):
        return np.ones(orig.shape[:2])
    return (orig[..., 3] > 0).astype(np.float64)


def match(hd, orig, scale, srgb=False, alpha_mode="own", wrap=False, sigma=2.0):
    s = int(scale)
    if s < 1 or hd.shape[0] != orig.shape[0] * s or hd.shape[1] != orig.shape[1] * s:
        return hd
    hdf = hd.astype(np.float64)
    col = _to_lin(hdf[..., :3]) * 255.0 if srgb else hdf[..., :3]
    ref = _to_lin(orig[..., :3].astype(np.float64)) * 255.0 if srgb else orig[..., :3].astype(np.float64)
    w = _visible(orig, alpha_mode)[..., None]
    diff = (ref - box_down(col, s)) * w
    # weighted (normalised) smoothing: texels nobody sees neither pull nor dilute the correction
    num, den = gauss(diff, sigma, wrap), gauss(w, sigma, wrap)
    corr = np.where(den > 1e-6, num / np.maximum(den, 1e-6), 0.0)
    col = col + upsample(corr, s, wrap)
    col = _to_srgb(col / 255.0) if srgb else np.clip(col, 0, 255)
    out = hd.copy()
    out[..., :3] = np.clip(np.round(col), 0, 255).astype(np.uint8)
    if alpha_mode == "colour":
        out[..., 3] = out[..., :3].mean(2).round().astype(np.uint8)
    return out


def restore_hidden(hd, orig, scale):
    s = int(scale)
    if s < 1 or hd.shape[0] != orig.shape[0] * s or hd.shape[1] != orig.shape[1] * s:
        return hd
    hidden = hd[..., 3] == 0
    if not hidden.any():
        return hd
    near = orig[..., :3].repeat(s, 0).repeat(s, 1)
    out = hd.copy()
    out[..., :3][hidden] = near[hidden]
    return out


def back_shift(hd, orig, scale, srgb=False):
    s = int(scale)
    col = box_down(hd[..., :3].astype(np.float64), s)
    ref = orig[..., :3].astype(np.float64)
    w = (orig[..., 3] > 0) if orig.shape[2] == 4 else np.ones(orig.shape[:2], bool)
    if not w.any():
        return np.zeros(3)
    return (col - ref)[w].mean(0)

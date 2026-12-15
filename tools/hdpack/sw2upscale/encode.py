# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (core); code only, no game data.
"""Core (game-agnostic): GPU-compressed DDS files from PNGs that already hold the texture's own channels.
usage: encode.py <spec.csv> <png dir> <dds dir> [--texconv PATH | --project P] [--check]
spec.csv columns: name (file name without .png), format (bc7 | bc4 | bc5 | rgba8), srgb (0/1: the sRGB variant, the
same bytes), mips (levels to write; 0 = the whole chain). Encoder: texconv (DirectXTex releases), GPU BC7 when
available. --check decodes every level 0 again and reports the worst PSNR against its PNG (channels the format keeps)."""
import argparse
import csv
import os
import subprocess
import sys
import tempfile
import time
from collections import defaultdict

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
DXGI = {("bc7", 0): "BC7_UNORM", ("bc7", 1): "BC7_UNORM_SRGB", ("bc4", 0): "BC4_UNORM", ("bc5", 0): "BC5_UNORM",
        ("rgba8", 0): "R8G8B8A8_UNORM", ("rgba8", 1): "R8G8B8A8_UNORM_SRGB"}
CHANNELS = {"bc7": 4, "bc4": 1, "bc5": 2, "rgba8": 4}


def encode(spec, src, dst, texconv):
    os.makedirs(dst, exist_ok=True)
    groups = defaultdict(list)
    for r in spec:
        groups[(r["format"], int(r["srgb"]), int(r["mips"]))].append(r["name"])
    t0 = time.time()
    for (fmt, srgb, mips), names in sorted(groups.items()):
        with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False) as fl:
            fl.write("\n".join(os.path.join(src, n + ".png") for n in names))
        cmd = [texconv, "-nologo", "-y", "-f", DXGI[(fmt, srgb)], "-m", str(mips), "-o", dst, "-flist", fl.name]
        if srgb:
            cmd.append("-srgb")  # sRGB in, sRGB out: the bytes unchanged, mips filtered in linear light
        p = subprocess.run(cmd, capture_output=True, text=True)
        os.unlink(fl.name)
        bad = [ln for ln in p.stdout.splitlines() if "FAILED" in ln or "ERROR" in ln]
        if p.returncode or bad:
            print(f"  texconv {DXGI[(fmt, srgb)]} m{mips}: exit {p.returncode}", *bad[:5], p.stderr[-500:], sep="\n    ")
        print(f"  {DXGI[(fmt, srgb)]:20} mips {mips}: {len(names)} files ({time.time() - t0:.0f} s)", flush=True)


def psnr(a, b):
    mse = ((a.astype(np.float64) - b.astype(np.float64)) ** 2).mean()
    return 99.0 if mse < 1e-9 else 10 * np.log10(255 ** 2 / mse)


def check(spec, src, dst):
    worst, missing = [], 0
    for r in spec:
        p = os.path.join(dst, r["name"] + ".dds")
        if not os.path.exists(p):
            missing += 1
            continue
        n = CHANNELS[r["format"]]
        a = np.array(Image.open(os.path.join(src, r["name"] + ".png")).convert("RGBA"))[..., :n]
        b = np.array(Image.open(p).convert("RGBA"))[..., :n] if n > 1 else np.array(Image.open(p))[..., None][..., :1]
        if b.shape[:2] != a.shape[:2]:
            worst.append((0.0, r["name"], "size"))
            continue
        worst.append((psnr(a, b), r["name"], r["format"]))
    worst.sort()
    vals = [w[0] for w in worst]
    print(f"check: {len(vals)} decoded, {missing} missing; PSNR vs PNG median {np.median(vals):.1f} dB, "
          f"worst {', '.join(f'{n} {f} {v:.1f}' for v, n, f in worst[:5])}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("spec")
    ap.add_argument("src")
    ap.add_argument("dst")
    ap.add_argument("--texconv", help="texconv.exe (default: the project file's texconv)")
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args()
    if not a.texconv:
        from sw2upscale.project import find_project
        a.texconv = find_project().texconv
    spec = list(csv.DictReader(open(a.spec, encoding="utf-8")))
    encode(spec, a.src, a.dst, a.texconv)
    if a.check:
        check(spec, a.src, a.dst)


if __name__ == "__main__":
    sys.exit(main())

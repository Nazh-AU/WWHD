# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# (WWHD, 16 Dec 2026) Written for setup's HD textures step; code only, no game data.
"""(WWHD adapter) The 2D set's particle textures: every texture of Common/Particle/Particle.szs (the effects' sprites:
sparkles, smoke, glows) added to manifest.csv as "2D effects", decoded to dump/<key>.png "as seen". The private
tooling added the same set by key after a whole-game scan (6-7 Dec 2026, wwhd_scan_all.py + wwhd_add_textures.py);
this reads only Particle.szs, so setup needs no whole-game scan. Run after extract.py (which rewrites manifest.csv).

usage: particles.py  (the project file from --project or SW2UP_PROJECT)
"""
import csv
import hashlib
import os
import subprocess
import sys

import numpy as np  # noqa: F401  (texdecode's arrays)
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from wwhd_paths import GAME, REPO_TOOLS, TEXDUMP, UP  # noqa: E402
sys.path.insert(0, REPO_TOOLS)
import shaderprep as sp  # noqa: E402  (Yaz0 and SARC readers)

import formats as F  # noqa: E402
import texdecode as T  # noqa: E402

SOURCE = "Common/Particle/Particle.szs"
CATEGORY = "2D effects"
BLOBS = os.path.join(UP, "cache", "blobs_particle")
RAW = os.path.join(UP, "cache", "raw_particle")
GX2_NAMES = {0x01: "R8", 0x02: "RG4", 0x07: "RG8", 0x08: "RGB565", 0x0A: "RGB5A1", 0x0B: "RGBA4", 0x19: "RGB10A2",
             0x1A: "RGBA8", 0x31: "BC1", 0x32: "BC2", 0x33: "BC3", 0x34: "BC4", 0x35: "BC5"}


def gx2_name(f):
    """the whole-game scan's format names (wwhd_scan_all.py), which the pack rules read (wwhd_packspec.py)"""
    base = GX2_NAMES.get(f & 0x3F, f"0x{f & 0x3F:X}")
    kind = {0x000: "", 0x100: "_UINT", 0x200: "_SNORM", 0x300: "_SINT", 0x400: "_SRGB", 0x800: "_FLOAT"}.get(
        f & 0xF00, f"_{f & 0xF00:X}")
    return base + kind


def main():
    for d in (BLOBS, RAW, os.path.join(UP, "dump")):
        os.makedirs(d, exist_ok=True)
    uses = []  # (path, name, info, blob)
    b = open(os.path.join(GAME, *SOURCE.split("/")), "rb").read()
    for path, data in sp.walk(b, SOURCE):
        if not (path.lower().endswith(".bfres") or data[:4] == b"FRES"):
            continue
        bp = os.path.join(BLOBS, hashlib.sha1(data).hexdigest()[:20] + ".bin")
        if not os.path.exists(bp):
            with open(bp, "wb") as f:
                f.write(data)
        uses += [(path, t["name"], t, bp) for t in F.bfres_textures(data)]
    jobs, first = [], {}
    for path, name, i, blob in uses:
        k = (blob, i["offset"])
        if k in first:
            continue
        first[k] = len(jobs)
        out = os.path.join(RAW, f"{len(jobs):05d}.bin")
        jobs.append((f"{blob} {i['offset']} {i['size']} {i['gx2']:x} {i['width']} {i['height']} {i.get('depth', 1) or 1} "
                     f"{i.get('dim', 1)} {i['tilemode']} {i['swizzle']:x} {out}", path, name, i, out))
    r = subprocess.run([TEXDUMP], input="\n".join(j[0] for j in jobs) + "\n", capture_output=True, text=True)
    lines = r.stdout.splitlines()
    if len(lines) != len(jobs):
        sys.exit(f"texdump gave {len(lines)} lines for {len(jobs)} jobs")
    man_path = os.path.join(UP, "manifest.csv")
    man = list(csv.DictReader(open(man_path, encoding="utf-8")))
    fields = list(man[0].keys())
    have = {row["hash"] for row in man}
    added, errors = [], 0
    by_key = {}
    for line, (_, path, name, i, out) in zip(lines, jobs):
        p = line.split()
        if p[0] != "OK":
            errors += 1
            continue
        key = p[3]
        g = by_key.setdefault(key, dict(path=path, name=name, i=i, out=out, surf=int(p[2]), names=set(), n=0))
        g["names"].add(name)
    for path, name, i, blob in uses:  # every use counted (the manifest's "uses")
        p = lines[first[(blob, i["offset"])]].split()
        if p[0] == "OK" and p[3] in by_key:
            by_key[p[3]]["n"] += 1
    for key, g in by_key.items():
        if key in have:
            continue
        i = g["i"]
        data = T.decode_data(open(g["out"], "rb").read(), i["gx2"], i["width"], i["height"])
        vis = T.visual(data, i["sel"])
        Image.fromarray(vis, "RGBA").save(os.path.join(UP, "dump", key + ".png"), compress_level=6)
        row = {f: "" for f in fields}
        row.update(hash=key, source=f"{g['path']}/{g['name']}", name=g["name"], uses=g["n"],
                   archives=SOURCE.split("/")[-1], other_names=";".join(sorted(g["names"] - {g["name"]}))[:200],
                   format=gx2_name(i["gx2"]), gx2_format=f"0x{i['gx2']:X}", tile_mode=i["tilemode"],
                   swizzle=f"0x{i['swizzle']:X}", mips=i.get("mips", 1), width=i["width"], height=i["height"],
                   surf_size=g["surf"], file_bytes=i["size"], alpha="yes" if (vis[..., 3] < 255).any() else "no",
                   component_sel="".join("RGBA01"[s] for s in i["sel"]), language="all", category=CATEGORY)
        man.append(row)
        added.append(key)
    with open(man_path, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        w.writerows(man)
    print(f"particles: {len(by_key)} textures in {SOURCE}, {len(added)} added to manifest.csv ({len(man)} rows), "
          f"texdump errors {errors}", flush=True)


if __name__ == "__main__":
    main()

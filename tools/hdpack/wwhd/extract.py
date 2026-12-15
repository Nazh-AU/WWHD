# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (WWHD adapter); code only, no game data.
"""Extract every 2D texture of WWHD (layouts' BFLIM, fonts' BFFNT sheets, the Misc wipe) to PNG named by the HD key
(HASH.md), and write manifest.csv. Reads the game files only; writes under the project's work folder."""
import collections
import csv
import hashlib
import os
import re
import subprocess
import sys

import numpy as np
from PIL import Image

from wwhd_paths import REPO_TOOLS  # noqa: E402
sys.path.insert(0, REPO_TOOLS)
import shaderprep as sp  # noqa: E402  (Yaz0 and SARC readers)

import formats as F  # noqa: E402
import texdecode as T  # noqa: E402

from wwhd_paths import GAME  # noqa: E402
from wwhd_paths import UP  # noqa: E402  (the project file's work folder)
BLOBS = os.path.join(UP, "cache", "blobs")
RAW = os.path.join(UP, "cache", "raw")
DUMP = os.path.join(UP, "dump")
from wwhd_paths import TEXDUMP  # noqa: E402
for d in (BLOBS, RAW, DUMP):
    os.makedirs(d, exist_ok=True)

LANGS = {"permanent_2d_UsEnglish.pack": "en", "permanent_2d_UsFrench.pack": "fr", "permanent_2d_UsSpanish.pack": "es"}

# ---------------------------------------------------------------- categories (by layout archive, then texture name)
ARCHIVE_CATS = [
    ("map", r"^(TreMap|DungeonMap|MenuMap|Map_|WarpMap|BtnMapBalloon|BtnMapIcon|BtnFloor|MapIcon|SeaMap|IslandName)"),
    ("title/logo", r"^(Title|Boot|Opening|StartSeq|Ending|StaffRoll|E3)"),
    ("prompts", r"^(BtnController|SelectController|CommandGuide|CommandA|KeyIcon|ScrollKeyIcon|Shortcut|BatonInput|"
                r"BatonSign|ControlWind|BtnControlWind|CrawlingDirection)"),
    ("icons", r"^(Bubble_00|BtnItemIcon|BtnDungeonItemIcon|BtnCollectIcon|BtnTriforce|Collection|Triforce|BtnPictograph|"
              r"PictographList|LoopBossIcon|BestShotMark|BtnFishMan|IconSlideArea)"),
    ("HUD", r"^(Main_|Heart_|HeartSea|HeartIsland|MagicBar|Rupy|CompassClock|BossHP|EnemyHP|DungeonKey|Time_|SwimTime|"
            r"Arrow_|Cursor|Telescope|Moon|Fairy|Squid|Terry|Submarine|GhostShip|EnemyTower|TincleTower|SecretEntrance|"
            r"BoatRace|CannonGame|Auction|LoadingIcon|Bomb|Camera|Pictograph|CollectMap)"),
]
NAME_CATS = [
    ("baked-in text", r"((?<!Logo)(?<!Base)Title_\d|Text_\d|MapFont|TincleName|CountNum|RupyNumber|Number_\d)"),
    ("2D effects", r"(glow|light_|shine|gradation|grad_|blur|kira|flash|wipe|shadow|noise|effect|particle|bloom|"
                   r"searchlight|^white_|^alpha_)"),
]


def category(archive, tex, lang_specific, font):
    if font:
        return "fonts"
    if lang_specific:
        return "baked-in text"
    for cat, rx in NAME_CATS:
        if re.search(rx, tex, re.I):
            return cat
    for cat, rx in ARCHIVE_CATS:
        if re.search(rx, archive):
            return cat
    return "menus"


# ---------------------------------------------------------------- 1. walk the 2D archives
def sources():
    """yield (source label, language, archive name, inner path, bytes) for every 2D container"""
    pack_dir = os.path.join(GAME, "Common", "Pack")
    for pack, lang in LANGS.items():
        b = open(os.path.join(pack_dir, pack), "rb").read()
        for path, data in sp.walk(b, "Common/Pack/" + pack):
            yield path, lang, path.split("/")[3], data
    lay = os.path.join(GAME, "Common", "Layout")
    for f in sorted(os.listdir(lay)):
        b = open(os.path.join(lay, f), "rb").read()
        for path, data in sp.walk(b, "Common/Layout/" + f):
            yield path, "common", f, data
    b = open(os.path.join(GAME, "Common", "Misc", "Misc.szs"), "rb").read()
    for path, data in sp.walk(b, "Common/Misc/Misc.szs"):
        yield path, "common", "Misc.szs", data


def category_all(archives, tex, lang_specific, font):
    if font or lang_specific:
        return category("", tex, lang_specific, font)
    for cat, rx in NAME_CATS:
        if re.search(rx, tex, re.I):
            return cat
    for cat, rx in ARCHIVE_CATS:
        if any(re.search(rx, a) for a in archives):
            return cat
    return "menus"


print("walking archives...", flush=True)
textures = []  # dicts: source, lang, archive, name, kind, info, blob
pane_sizes = collections.defaultdict(list)  # texture name -> [(w1080, h1080, kind)]
blob_of = {}
for path, lang, archive, data in sources():
    ext = os.path.splitext(path)[1].lower()
    infos = []
    if ext == ".bflim":
        infos = [(os.path.basename(path)[:-6], F.bflim(data), "layout")]
    elif ext == ".bffnt":
        infos = [(f"{os.path.basename(path)[:-6]}#sheet{s['sheet']}", s, "font") for s in F.bffnt_sheets(data)]
    elif ext == ".bfres" and archive == "Misc.szs":
        infos = [(t["name"], t, "bfres") for t in F.bfres_textures(data) if t["name"] == "wipe_00"]
    elif ext == ".bflyt":
        try:
            lw, lh, sizes = F.bflyt_texture_sizes(data)
            k = 1080.0 / lh if lh else 1.5
            for tex, lst in sizes.items():
                tex = tex[:-6] if tex.lower().endswith(".bflim") else tex
                for (pw, ph, kind) in lst:
                    pane_sizes[tex].append((pw * k, ph * k, kind, lw, lh))
        except Exception as ex:  # noqa: BLE001
            print("  layout", path, ex)
        continue
    if not infos:
        continue
    sha = hashlib.sha1(data).hexdigest()[:20]
    bp = os.path.join(BLOBS, sha + ".bin")
    if sha not in blob_of:
        if not os.path.exists(bp):
            open(bp, "wb").write(data)
        blob_of[sha] = bp
    for name, info, kind in infos:
        textures.append(dict(source=path, lang=lang, archive=archive, name=name, kind=kind, info=info, blob=bp))
print(f"  {len(textures)} texture uses, {len(blob_of)} unique containers", flush=True)

# ---------------------------------------------------------------- 2. detile and hash (texdump: the runtime's AddrLib)
jobs, job_of = [], {}
for t in textures:
    i = t["info"]
    key = (t["blob"], i["offset"])
    if key in job_of:
        continue
    out = os.path.join(RAW, f"{len(jobs):05d}.bin")
    depth = i.get("depth", 1) or 1
    dim = i.get("dim", 1)
    jobs.append(f"{t['blob']} {i['offset']} {i['size']} {i['gx2']:x} {i['width']} {i['height']} {depth} {dim} "
                f"{i['tilemode']} {i['swizzle']:x} {out}")
    job_of[key] = len(jobs) - 1
print(f"texdump: {len(jobs)} jobs", flush=True)
r = subprocess.run([TEXDUMP], input="\n".join(jobs) + "\n", capture_output=True, text=True)
results = {}
errors = []
for line, job in zip(r.stdout.splitlines(), jobs):
    p = line.split()
    if p[0] == "OK":
        results[job] = dict(raw=p[1], surf=int(p[2]), hash=p[3], pitch=int(p[4]), hwtm=int(p[5]))
    else:
        errors.append(line)
print(f"  ok {len(results)}, errors {len(errors)}", flush=True)
for e in errors[:20]:
    print("  ", e)

with open(os.path.join(UP, "cache", "jobs.tsv"), "w") as f:
    for job in jobs:
        r_ = results.get(job)
        f.write(job + "\t" + (f"{r_['hash']} {r_['surf']}" if r_ else "ERR") + "\n")

# ---------------------------------------------------------------- 3. group by hash, decode to PNG
by_hash = collections.OrderedDict()
for t in textures:
    job = jobs[job_of[(t["blob"], t["info"]["offset"])]]
    res = results.get(job)
    if not res:
        continue
    by_hash.setdefault(res["hash"], dict(res=res, uses=[]))["uses"].append(t)

name_hashes = collections.defaultdict(lambda: collections.defaultdict(set))  # name -> lang -> hashes
for h, g in by_hash.items():
    for u in g["uses"]:
        if u["lang"] in ("en", "fr", "es"):
            name_hashes[u["name"]][u["lang"]].add(h)
lang_names = {n for n, d in name_hashes.items() if len({frozenset(v) for v in d.values()}) > 1 or len(d) < 3}

rows = []
conflicts = []
for h, g in by_hash.items():
    kinds = {(u["info"]["gx2"], u["info"]["width"], u["info"]["height"], u["info"]["swizzle"], u["info"]["sel"])
             for u in g["uses"]}
    if len(kinds) > 1:
        conflicts.append((h, kinds, sorted({u["name"] for u in g["uses"]})))
    t0 = g["uses"][0]
    i = t0["info"]
    w, hh = i["width"], i["height"]
    raw = open(g["res"]["raw"], "rb").read()
    data = T.decode_data(raw, i["gx2"], w, hh)
    vis = T.visual(data, i["sel"])
    png = os.path.join(DUMP, h + ".png")
    if not os.path.exists(png):
        Image.fromarray(vis, "RGBA").save(png, optimize=False, compress_level=6)
    langs = sorted({u["lang"] for u in g["uses"]})
    font = t0["kind"] == "font"
    # language: the same texture name in another language's pack with other contents = language-specific
    packs = [l_ for l_ in langs if l_ != "common"]
    lang_specific = bool(packs) and set(packs) != {"en", "fr", "es"} and any(u["name"] in lang_names for u in g["uses"])
    has_alpha = bool((vis[..., 3] < 255).any())
    sizes = []
    for u in g["uses"]:
        sizes += pane_sizes.get(u["name"], [])
    if sizes:
        big = max(sizes, key=lambda s: s[0] * s[1])
        screen = f"{big[0]:.0f}x{big[1]:.0f}"
        layout = f"{big[3]:.0f}x{big[4]:.0f}"
        ratio = max(big[0] / w, big[1] / hh)
    else:
        screen, layout, ratio = "", "", 0
    names = sorted({u["name"] for u in g["uses"]})
    archives = sorted({u["archive"] for u in g["uses"]})
    rows.append(dict(
        hash=h, source=t0["source"], name=t0["name"], uses=len(g["uses"]), archives=";".join(archives[:6]),
        other_names=";".join(n for n in names if n != t0["name"])[:200],
        format=i["fmt"], gx2_format=f"0x{i['gx2']:X}", tile_mode=i["tilemode"], swizzle=f"0x{i['swizzle']:X}",
        mips=i["mips"], width=w, height=hh, surf_size=g["res"]["surf"], file_bytes=i["size"],
        alpha="yes" if has_alpha else "no", component_sel="".join("RGBA01"[s] for s in i["sel"]),
        language="all" if (not packs or set(packs) == {"en", "fr", "es"}) else "+".join(packs),
        category=category_all(archives, t0["name"], lang_specific, font),
        screen_1080p=screen, layout_size=layout, screen_per_texel=f"{ratio:.2f}" if ratio else ""))

# language variants: pair each language-specific texture with its counterparts by (archive, name)
by_name = collections.defaultdict(set)
for r_ in rows:
    if r_["category"] == "baked-in text":
        by_name[(r_["archives"], r_["name"])].add(r_["language"])

fields = list(rows[0].keys())
with open(os.path.join(UP, "manifest.csv"), "w", newline="", encoding="utf-8") as f:
    wtr = csv.DictWriter(f, fieldnames=fields)
    wtr.writeheader()
    for r_ in sorted(rows, key=lambda r_: (r_["category"], r_["archives"], r_["name"])):
        wtr.writerow(r_)
print(f"manifest: {len(rows)} unique textures; same key, different description: {len(conflicts)}", flush=True)
for c_ in conflicts:
    print("  conflict", c_)
c = collections.Counter(r_["category"] for r_ in rows)
for k, v in c.most_common():
    print(f"  {k:14} {v}")
open(os.path.join(UP, "cache", "texdump_errors.txt"), "w").write("\n".join(errors))

# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# (WWHD, 16 Dec 2026) Written for setup's HD textures step; code only, no game data.
"""Setup's HD textures step (tools/setup/setup.ps1 step 7): makes the HD 2D art pack (menus, map, icons, HUD, text,
2D effects; 2x) from the player's own game files, on the player's PC. Nothing is downloaded from us and nothing
leaves the PC: the pack is derived from the game and is for the player's own console only.

  hdpack.py trial --tools DIR --work DIR [--gpu N]
      the device check: the upscaler on a picture this script draws (no game data), timed, on every Vulkan device it
      lists (a graphics card or built-in graphics); the fastest that works is kept. Prints one JSON line: ok, gpu
      (the device number to give build), device (its name), seconds, the estimate for the whole pack in minutes,
      and each device tried.
  hdpack.py build --game CONTENT --tools DIR --work DIR --out DIR [--gpu N] [--rebuild]
      the pack: extract (extract.py, particles.py) -> upscale (model A, 2x; sw2upscale.runner) -> colour match ->
      quick checks (sw2upscale.audit) -> which textures go in (wwhd_packspec.py) -> channel order -> DDS (texconv;
      decoded back and compared) -> pack.json and crc.txt in --out.
      A re-run skips each texture whose stamp (its original's bytes, the model, the scale, these settings) matches:
      only what changed or was interrupted is redone. --rebuild starts over.

--tools holds what setup downloads and builds: realesrgan/realesrgan-ncnn-vulkan.exe and realesrgan/models/ (the
official Real-ESRGAN release), texconv/texconv.exe (the official DirectXTex release), texdump/texdump.exe (built
from wwhd/texdump.cpp with the runtime's own AddrLib). --gpu N picks a Vulkan device (default: the program's own
choice; setup passes the one the trial kept). Any Vulkan device will do, integrated graphics included; there is no
CPU path (the official realesrgan-ncnn-vulkan has none: -g -1 is "invalid gpu device").
"""
import argparse
import csv
import datetime
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
import zlib
from concurrent.futures import ProcessPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
for _p in (HERE, os.path.join(HERE, "wwhd")):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import numpy as np  # noqa: E402
from PIL import Image  # noqa: E402

FORMAT = 1           # pack.json's format version (the runtime may read it later)
SCALE = 2            # v0.6.0: 2x only
SETTINGS = "s1"      # change when a stage's output would change: every stamp is then stale
BATCH = 150          # textures per upscaler run (an interrupted run loses at most one batch)
# The 2D set's upscaler work in megapixels at 2x input (padded images, alpha apart): what the estimate scales by.
# The USA game (16 Dec 2026): 1,545 textures, 67.6 Mpx; RTX 5090: 3.5 Mpx/s in the trial, 61 s for the set.
WORK_MPX = 133.0
OVERHEAD_S = 150     # extraction, colour match, checks, encoding: 97 s on a 16-thread desktop (16 Dec 2026), with margin


def say(text):
    print(text, flush=True)


def tool_paths(tools):
    ext = ".exe" if sys.platform == "win32" else ""
    return dict(exe=os.path.join(tools, "realesrgan", "realesrgan-ncnn-vulkan" + ext),
                models=os.path.join(tools, "realesrgan", "models"),
                texconv=os.path.join(tools, "texconv", "texconv" + ext),
                texdump=os.path.join(tools, "texdump", "texdump" + ext))


def repo_root():
    return os.path.dirname(os.path.dirname(HERE))


# ---------------------------------------------------------------------------------------------------------- trial
def trial_picture(w, h):
    """a test picture drawn here (no game data): gradients, rings, lines and soft alpha, like 2D art"""
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    r = (x / w * 255)
    g = (y / h * 255)
    b = 128 + 127 * np.sin(x / 7.0) * np.cos(y / 9.0)
    ring = (np.hypot(x - w / 2, y - h / 2) % 24) < 3
    rgb = np.stack([r, g, b], -1)
    rgb[ring] = (250, 240, 200)
    rgb[(x.astype(int) % 32) < 2] = (20, 20, 30)
    return np.clip(rgb, 0, 255).astype(np.uint8)


TRIAL_TIMEOUT_S = 180  # one trial run on one device (a hung driver must not hold setup for long)


def run_once(exe, models, src, dst, gpu, timeout=600):
    cmd = [exe, "-i", src, "-o", dst, "-n", "realesr-animevideov3-x2", "-s", "2", "-m", models, "-f", "png"]
    if gpu is not None:
        cmd += ["-g", str(gpu)]
    os.makedirs(dst, exist_ok=True)  # (a folder that does not exist is taken for a file name)
    t0 = time.time()
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return False, float(timeout), "timed out"
    except OSError as e:
        return False, 0.0, str(e)
    return r.returncode == 0, time.time() - t0, (r.stderr or "") + (r.stdout or "")


def vulkan_devices(log):
    """The Vulkan devices the upscaler lists as it starts ("[0 NVIDIA GeForce RTX 5090]  queueC=..."): every one
    ncnn found, integrated graphics included, as (number, name) in its order."""
    seen = {}
    for num, name in re.findall(r"^\[(\d+) ([^\]]+)\]", log, re.M):
        seen.setdefault(int(num), name.strip())
    return sorted(seen.items())


def last_line(log):
    return (log.strip().splitlines() or ["no result"])[-1][:200]


def trial_device(run, base, gpu):
    """The trial on one device: a tiny picture times the program's start, a bigger one its speed (bigger again on a
    fast device, so the difference is long enough to measure). run(src, dst, gpu) -> (ok, seconds, log).
    Returns {ok, seconds, startup_s, mpx_per_s, estimate_s} or {ok: False, error}."""
    sizes = {"small": 32, "big": 512, "bigger": 1536}
    times = {}
    for name, n in sizes.items():
        if name == "bigger" and times["big"] - times["small"] > 1.5:
            break
        src, dst = os.path.join(base, name, "in"), os.path.join(base, name, "out")
        os.makedirs(src, exist_ok=True)
        Image.fromarray(trial_picture(n, n), "RGB").save(os.path.join(src, "t.png"))
        ok, secs, log = run(src, dst, gpu)
        res = os.path.join(dst, "t.png")
        if not ok or not os.path.exists(res) or Image.open(res).size != (2 * n, 2 * n):
            return dict(ok=False, error=last_line(log))
        px = np.array(Image.open(res).convert("RGB")).astype(np.float32)
        if px.std() < 5:  # (a broken driver can give a black or flat picture)
            return dict(ok=False, error="the result is blank")
        times[name] = secs
    startup = times["small"]
    last = "bigger" if "bigger" in times else "big"
    work = max(times[last] - startup, 0.05)
    rate = (sizes[last] ** 2) / 1e6 / work
    batches = 1542 // BATCH + 1
    est = startup * batches + WORK_MPX / rate + OVERHEAD_S
    return dict(ok=True, seconds=round(times[last], 2), startup_s=round(startup, 2), mpx_per_s=round(rate, 3),
                estimate_s=est)


def trial(a, run=None):
    """Setup's device check. The upscaler runs on any Vulkan device (a graphics card or the processor's built-in
    graphics); the official release has no CPU path (-g -1 is "invalid gpu device"). So: list the Vulkan devices,
    try the trial on each (only --gpu N when given), and keep the one with the shortest estimate. Prints one JSON line:
    ok, gpu (the device number for build --gpu), device (its name), seconds, mpx_per_s, estimate_min, devices (each
    one tried: gpu, device, ok, error or estimate_min) and, when not ok, reason ("no-vulkan": no device found;
    "failed": none worked) and error."""
    t = tool_paths(a.tools)
    no_exe = run is None and not os.path.exists(t["exe"])
    if run is None:
        def run(src, dst, gpu):
            return run_once(t["exe"], t["models"], src, dst, gpu, TRIAL_TIMEOUT_S)
    base = os.path.join(a.work, "trial")
    shutil.rmtree(base, ignore_errors=True)
    out = dict(ok=False, gpu=None, device="", seconds=0.0, mpx_per_s=0.0, startup_s=0.0, estimate_min=0, devices=[])

    def done(code):
        shutil.rmtree(base, ignore_errors=True)
        print(json.dumps(out))
        return code

    # the device list: the upscaler prints it as it starts, whatever happens after (a tiny picture, the program's
    # own choice of device)
    src, dst = os.path.join(base, "list", "in"), os.path.join(base, "list", "out")
    os.makedirs(src)
    Image.fromarray(trial_picture(32, 32), "RGB").save(os.path.join(src, "t.png"))
    _, _, log = run(src, dst, None)
    devices = vulkan_devices(log)
    if a.gpu is not None:
        devices = [d for d in devices if d[0] == a.gpu] or [(a.gpu, "")]
    if not devices:
        # (a program that hung or did not start says nothing about the devices)
        out.update(reason="failed" if no_exe or log in ("timed out", "") else "no-vulkan",
                   error=last_line(log))
        return done(1)
    best = None
    for num, name in devices:
        r = trial_device(run, os.path.join(base, "gpu%d" % num), num)
        entry = dict(gpu=num, device=name, ok=r["ok"])
        if r["ok"]:
            entry["estimate_min"] = int(r["estimate_s"] / 60) + 1
            if best is None or r["estimate_s"] < best[2]["estimate_s"]:
                best = (num, name, r)
        else:
            entry["error"] = r["error"]
        out["devices"].append(entry)
    if best is None:
        errs = ["%s: %s" % (d["device"] or "device %d" % d["gpu"], d["error"]) for d in out["devices"]]
        out.update(reason="failed", error="; ".join(errs)[:400])
        return done(1)
    num, name, r = best
    out.update(ok=True, gpu=num, device=name, seconds=r["seconds"], startup_s=r["startup_s"],
               mpx_per_s=r["mpx_per_s"], estimate_min=int(r["estimate_s"] / 60) + 1)
    return done(0)


# ---------------------------------------------------------------------------------------------------------- build
def game_identity(content):
    """the game's title id and version from meta/meta.xml (next to content/): for pack.json"""
    meta = os.path.join(os.path.dirname(os.path.abspath(content)), "meta", "meta.xml")
    try:
        x = open(meta, encoding="utf-8", errors="replace").read()
    except OSError:
        return {}
    get = lambda tag: (re.search(rf"<{tag}[^>]*>([^<]*)</{tag}>", x) or [None, ""])[1].strip()  # noqa: E731
    tid = get("title_id").upper()
    region = {"0005000010143500": "USA", "0005000010143600": "EUR", "0005000010143400": "JPN"}.get(tid, "")
    return dict(title_id=tid, version=get("title_version"), region=region)


def write_project(a, t):
    p = os.path.join(a.work, "wwhd.project.json")
    d = dict(title="WWHD HD 2D art (setup)", work=".", texconv=t["texconv"], adapter=os.path.join(HERE, "wwhd"),
             upscaler=dict(exe=t["exe"], models=t["models"], backend="ncnn", gpu=a.gpu),
             game=dict(content=os.path.abspath(a.game), repo=repo_root(), texdump=t["texdump"]))
    with open(p, "w", encoding="utf-8") as f:
        json.dump(d, f, indent=1)
    return p


class Stamps:
    """per stage, per texture: what its result was made from. A mismatch (or a missing file) redoes the texture."""

    def __init__(self, path, version, rebuild):
        self.path = path
        self.d = {}
        if not rebuild and os.path.exists(path):
            try:
                self.d = json.load(open(path, encoding="utf-8"))
            except ValueError:
                self.d = {}
        if self.d.get("version") != version:
            self.d = {"version": version}

    def get(self, stage, key):
        return self.d.get(stage, {}).get(key)

    def set(self, stage, key, value):
        self.d.setdefault(stage, {})[key] = value

    def drop(self, stage):
        self.d.pop(stage, None)

    def save(self):
        tmp = self.path + ".part"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(self.d, f)
        os.replace(tmp, self.path)


def file_id(path):
    with open(path, "rb") as f:
        return hashlib.sha1(f.read()).hexdigest()[:16]


def eta(done, total, t0):
    if not done:
        return ""
    left = (time.time() - t0) / done * (total - done)
    return f", about {int(left / 60) + 1} min left" if left > 60 else f", about {int(left) + 1} s left"


def colour_job(args):
    import bulk  # (in the worker process)
    r, scale, raw, final, dump = args
    bulk.finish(r, scale, raw, final, dump)
    return r["hash"]


def build(a):
    t0 = time.time()
    times = {}
    t = tool_paths(a.tools)
    for k in ("exe", "texconv", "texdump"):
        if not os.path.exists(t[k]):
            sys.exit(f"missing: {t[k]}")
    if not os.path.isdir(os.path.join(a.game, "Common", "Layout")):
        sys.exit(f"not the game's content folder (no Common\\Layout): {a.game}")
    os.makedirs(a.work, exist_ok=True)
    os.environ["SW2UP_PROJECT"] = write_project(a, t)
    env = dict(os.environ)
    import bulk
    import wwhd_packspec
    from sw2upscale import audit, encode, runner
    from sw2upscale.project import find_project
    import adapter

    up = a.work
    dump = os.path.join(up, "dump")
    raw = os.path.join(up, f"raw_x{SCALE}")
    final = os.path.join(up, f"x{SCALE}")
    data = os.path.join(up, f"data_x{SCALE}")
    reports = os.path.join(up, "reports")
    for d in (raw, final, data, reports, a.out):
        os.makedirs(d, exist_ok=True)
    stamps = Stamps(os.path.join(up, "stamps.json"), f"{SETTINGS}|{bulk.MODEL}|{SCALE}", a.rebuild)
    if a.rebuild:
        for d in (raw, final, data):
            shutil.rmtree(d, ignore_errors=True)
            os.makedirs(d)

    # 1. the 2D textures from the game files (each run: about half a minute; the PNGs already there are kept)
    say("[1/6] reading the 2D textures from your game files")
    s = time.time()
    for script in ("extract.py", "particles.py"):
        r = subprocess.run([sys.executable, os.path.join(HERE, "wwhd", script)], env=env, capture_output=True,
                           text=True)
        if r.returncode != 0:
            sys.exit(f"{script} failed:\n{(r.stdout + r.stderr)[-2000:]}")
        last = [ln for ln in r.stdout.splitlines() if ln.startswith(("manifest:", "particles:"))]
        for ln in last:
            say("  " + ln)
    rows = list(csv.DictReader(open(os.path.join(up, "manifest.csv"), encoding="utf-8")))
    src_id = {r["hash"]: file_id(os.path.join(dump, r["hash"] + ".png")) for r in rows}
    times["extract"] = time.time() - s
    say(f"  {len(rows)} textures ({times['extract']:.0f} s)")

    # 2. upscale (model A, 2x), in batches; the stamps are saved after each batch
    s = time.time()
    todo = [r for r in rows if stamps.get("up", r["hash"]) != src_id[r["hash"]]
            or not os.path.exists(os.path.join(raw, r["hash"] + ".png"))]
    say(f"[2/6] upscaling: {len(todo)} to do, {len(rows) - len(todo)} already done")
    be = find_project().backend()
    for i in range(0, len(todo), BATCH):
        part = todo[i:i + BATCH]
        items = [dict(name=r["hash"], path=os.path.join(dump, r["hash"] + ".png"), pad="edge",
                      alpha=bulk.alpha_kind(r)) for r in part]
        runner.upscale(items, bulk.STEPS[SCALE], SCALE, raw, os.path.join(up, "tmp"), be, log=lambda *_: None)
        for r in part:
            stamps.set("up", r["hash"], src_id[r["hash"]])
        stamps.save()
        done = min(i + BATCH, len(todo))
        say(f"  {done} of {len(todo)} ({time.time() - s:.0f} s{eta(done, len(todo), s)})")
    times["upscale"] = time.time() - s

    # 3. colours matched to the originals (all cores)
    s = time.time()
    todo = [r for r in rows if stamps.get("cm", r["hash"]) != stamps.get("up", r["hash"])
            or not os.path.exists(os.path.join(final, r["hash"] + ".png"))]
    say(f"[3/6] matching colours to the originals: {len(todo)} to do")
    if todo:
        with ProcessPoolExecutor() as ex:
            for n, key in enumerate(ex.map(colour_job, [(r, SCALE, raw, final, dump) for r in todo], chunksize=8), 1):
                stamps.set("cm", key, stamps.get("up", key))
                if n % 300 == 0:
                    say(f"  {n} of {len(todo)}")
        stamps.save()
    times["colour"] = time.time() - s
    say(f"  done ({times['colour']:.0f} s)")

    # 4. quick checks, and which textures go in the pack (noise patterns and thin strokes stay original)
    s = time.time()
    say("[4/6] quick checks")
    aud = os.path.join(reports, f"audit_x{SCALE}.csv")
    spec_path = os.path.join(reports, f"spec_x{SCALE}.csv")
    excluded = os.path.join(reports, f"kept_original_x{SCALE}.csv")
    audit.main(dump, final, SCALE, aud)
    wwhd_packspec.main(SCALE, aud, spec_path, excluded)
    spec = list(csv.DictReader(open(spec_path, encoding="utf-8")))
    arows = list(csv.DictReader(open(aud, encoding="utf-8")))
    psnr = np.array([float(r["psnr_colour"]) for r in arows])
    shift = np.array([float(r["colour_shift"]) for r in arows])
    say(f"  {len(arows)} checked: colour vs the original (box-reduced), PSNR median {np.median(psnr):.1f} dB, "
        f"lowest {psnr.min():.1f}; colour shift median {np.median(shift):.2f}, largest {shift.max():.2f}")
    times["checks"] = time.time() - s

    # 5. the textures' own channel order, then DDS (BC7 / BC4 / BC5, mips where the original has them)
    s = time.time()
    man = {r["hash"]: r for r in rows}
    want = {r["name"]: r for r in spec}
    enc = []
    bad = []
    for key, sr in want.items():
        stamp = f"{stamps.get('cm', key)}|{sr['format']}|{sr['srgb']}|{sr['mips']}"
        dds = os.path.join(a.out, key + ".dds")
        if stamps.get("dds", key) == stamp and os.path.exists(dds):
            continue
        r = man[key]
        vis = np.array(Image.open(os.path.join(final, key + ".png")).convert("RGBA"))
        w, h = int(r["width"]), int(r["height"])
        if vis.shape[1] != w * SCALE or vis.shape[0] != h * SCALE:
            bad.append(key)
            continue
        Image.fromarray(adapter.pack_image(vis, r), "RGBA").save(os.path.join(data, key + ".png"), compress_level=1)
        enc.append((sr, stamp))
    say(f"[5/6] encoding: {len(enc)} to do, {len(want) - len(enc) - len(bad)} already done")
    if enc:
        encode.encode([sr for sr, _ in enc], data, a.out, t["texconv"])
        encode.check([sr for sr, _ in enc], data, a.out)
        for sr, stamp in enc:
            if os.path.exists(os.path.join(a.out, sr["name"] + ".dds")):
                stamps.set("dds", sr["name"], stamp)
        stamps.save()
    stale = [f for f in os.listdir(a.out) if f.endswith(".dds") and f[:-4] not in want]
    for f in stale:  # (a texture no longer in the pack: e.g. a rule now keeps it original)
        os.remove(os.path.join(a.out, f))
    missing = [k for k in want if not os.path.exists(os.path.join(a.out, k + ".dds"))]
    times["encode"] = time.time() - s

    # 6. pack.json and crc.txt
    say("[6/6] writing pack.json and crc.txt")
    files = sorted(f for f in os.listdir(a.out) if f.endswith(".dds"))
    total = 0
    with open(os.path.join(a.out, "crc.txt"), "w", encoding="utf-8", newline="\n") as fc:
        for f in files:
            b = open(os.path.join(a.out, f), "rb").read()
            total += len(b)
            fc.write(f"{zlib.crc32(b):08x} {len(b)} {f}\n")
    commit = ""
    try:
        commit = subprocess.run(["git", "-C", repo_root(), "rev-parse", "--short", "HEAD"], capture_output=True,
                                text=True).stdout.strip()
    except OSError:
        pass
    kept = max(sum(1 for _ in open(excluded, encoding="utf-8")) - 1, 0) if os.path.exists(excluded) else 0
    info = dict(format=FORMAT, kind="2d", scale=SCALE, model=bulk.MODEL, tool_commit=commit or "unknown",
                textures=len(files), kept_original=kept, bytes=total, game=game_identity(a.game),
                made=datetime.datetime.now().astimezone().isoformat(timespec="seconds"), upscaler="realesrgan-ncnn-vulkan 20220424")
    with open(os.path.join(a.out, "pack.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(info, f, indent=1)
    times["total"] = time.time() - t0
    say(f"  {len(files)} DDS, {total / 2**20:.0f} MiB, {kept} kept as the original"
        + (f"; {len(missing)} NOT ENCODED: {', '.join(missing[:5])}" if missing else "")
        + (f"; {len(bad)} with a wrong size: {', '.join(bad[:5])}" if bad else ""))
    say("times: " + ", ".join(f"{k} {v:.0f} s" for k, v in times.items()))
    with open(os.path.join(reports, "times.json"), "w", encoding="utf-8") as f:
        json.dump(times, f)
    return 1 if (missing or bad) else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("trial", "build"):
        p = sub.add_parser(name)
        p.add_argument("--tools", required=True)
        p.add_argument("--work", required=True)
        p.add_argument("--gpu", type=int, default=None)
        if name == "build":
            p.add_argument("--game", required=True, help="the extracted game's content folder")
            p.add_argument("--out", required=True)
            p.add_argument("--rebuild", action="store_true")
    a = ap.parse_args()
    for k in ("tools", "work"):
        setattr(a, k, os.path.abspath(getattr(a, k)))
    if a.cmd == "trial":
        return trial(a)
    a.game, a.out = os.path.abspath(a.game), os.path.abspath(a.out)
    return build(a)


if __name__ == "__main__":
    sys.exit(main())

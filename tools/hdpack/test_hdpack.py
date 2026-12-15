# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# (WWHD, 16 Dec 2026) code only, no game data.
"""Checks for tools/hdpack (no game files, no PC tools needed): python tools/hdpack/test_hdpack.py
- what git tracks under tools/hdpack is code and notes only (no pictures, DDS, models, game data or lists made from
  it), and every code file carries the MPL 2.0 notice;
- the release guard refuses pictures and DDS under tools/hdpack and any hd2d/ pack folder;
- the trial's test picture is drawn here and is not blank; the trial tries every Vulkan device listed and keeps the
  fastest that works (a stand-in upscaler); the stamps redo what changed and keep the rest."""
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools", "release"))
CODE = {".py", ".cpp", ".md"}


def tracked():
    out = subprocess.run(["git", "-C", ROOT, "ls-files", "--", "tools/hdpack"], capture_output=True, text=True)
    return [ln for ln in out.stdout.splitlines() if ln]


def trial_devices(hdpack):
    """The trial tries every Vulkan device the upscaler lists and keeps the fastest that works (a stand-in for the
    upscaler: no program runs)."""
    import contextlib
    import io
    import types
    from PIL import Image
    LIST = ("[0 Some Discrete GPU]  queueC=2[8]  queueG=0[16]\n[0 Some Discrete GPU]  fp16-p/s/a=1/1/1\n"
            "[1 Some Integrated Graphics]  queueC=1[4]\n[1 Some Integrated Graphics]  subgroup=64\n")
    assert hdpack.vulkan_devices(LIST) == [(0, "Some Discrete GPU"), (1, "Some Integrated Graphics")]

    def fake(listing, works, speed=None):
        def run(src, dst, gpu):
            os.makedirs(dst, exist_ok=True)
            if gpu is not None and gpu not in works:
                return True, 0.1, listing + "vkQueueSubmit failed -4"
            im = Image.open(os.path.join(src, "t.png"))
            Image.fromarray(hdpack.trial_picture(im.width * 2, im.height * 2), "RGB").save(os.path.join(dst, "t.png"))
            secs = 0.2 + (im.width * im.height) / 1e6 / (speed or {}).get(gpu, 1.0)
            return True, secs, listing
        return run

    def go(run, gpu=None):
        with tempfile.TemporaryDirectory() as d:
            a = types.SimpleNamespace(tools=d, work=d, gpu=gpu)
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                rc = hdpack.trial(a, run)
            out = json.loads(buf.getvalue().strip().splitlines()[-1])
            assert (rc == 0) == out["ok"]
            return out

    # both work: the faster one is kept, whichever number it has
    o = go(fake(LIST, {0, 1}, {0: 0.2, 1: 3.0}))
    assert o["ok"] and o["gpu"] == 1 and o["device"] == "Some Integrated Graphics" and len(o["devices"]) == 2
    # the first fails: the integrated one is used
    o = go(fake(LIST, {1}))
    assert o["ok"] and o["gpu"] == 1 and [d["ok"] for d in o["devices"]] == [False, True]
    assert "vkQueueSubmit" in o["devices"][0]["error"]
    # none works: skipped, each reason kept
    o = go(fake(LIST, set()))
    assert not o["ok"] and o["reason"] == "failed" and "Some Discrete GPU" in o["error"]
    # no Vulkan device listed at all
    o = go(fake("invalid gpu device\n", set()))
    assert not o["ok"] and o["reason"] == "no-vulkan" and o["devices"] == []
    # --gpu N: only that one
    o = go(fake(LIST, {0, 1}, {0: 0.2, 1: 3.0}), gpu=0)
    assert o["ok"] and o["gpu"] == 0 and len(o["devices"]) == 1


def main():
    files = tracked() or [os.path.relpath(os.path.join(dp, f), ROOT).replace("\\", "/")
                          for dp, _, fs in os.walk(HERE) for f in fs if "__pycache__" not in dp]
    for f in files:
        ext = os.path.splitext(f)[1].lower()
        assert ext in CODE, f"{f}: not code (tools/hdpack holds code only)"
        if ext in (".py", ".cpp"):
            head = open(os.path.join(ROOT, f), encoding="utf-8").read(400)
            assert "SPDX-License-Identifier: MPL-2.0" in head and "mozilla.org/MPL/2.0" in head, f"{f}: no MPL notice"
    import guard
    def refused(name):
        return any(rx.search(name) for rx, _ in guard.BAD_NAME)
    for bad in ("tools/hdpack/x.png", "tools/hdpack/wwhd/0123456789abcdef.dds", "tools/hdpack/models/a.param",
                "build/sd/switch/wwhd/hd2d/2x/pack.json", "tools/hdpack/manifest.csv"):
        assert refused(bad), bad
    for ok in ("tools/hdpack/hdpack.py", "tools/hdpack/wwhd/texdump.cpp", "tools/hdpack/README.md"):
        assert not refused(ok), ok

    import hdpack
    pic = hdpack.trial_picture(64, 48)
    assert pic.shape == (48, 64, 3) and pic.std() > 20
    trial_devices(hdpack)
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "stamps.json")
        s = hdpack.Stamps(p, "v1", False)
        s.set("up", "k1", "a")
        s.set("up", "k2", "b")
        s.save()
        s = hdpack.Stamps(p, "v1", False)
        assert s.get("up", "k1") == "a" and s.get("up", "k2") == "b"
        assert hdpack.Stamps(p, "v2", False).get("up", "k1") is None  # other settings: all stale
        assert hdpack.Stamps(p, "v1", True).get("up", "k1") is None   # --rebuild
        json.load(open(p, encoding="utf-8"))
    print(f"test_hdpack: OK ({len(files)} files)")


if __name__ == "__main__":
    main()

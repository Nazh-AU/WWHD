# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# (WWHD, 16 Dec 2026) code only, no game data.
"""Checks for tools/hdpack (no game files, no PC tools needed): python tools/hdpack/test_hdpack.py
- what git tracks under tools/hdpack is code and notes only (no pictures, DDS, models, game data or lists made from
  it), and every code file carries the MPL 2.0 notice;
- the release guard refuses pictures and DDS under tools/hdpack and any hd2d/ pack folder;
- the trial's test picture is drawn here and is not blank; the stamps redo what changed and keep the rest."""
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

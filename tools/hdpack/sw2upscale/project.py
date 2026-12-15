# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (core); code only, no game data.
"""Core (game-agnostic): the project file. It tells the core where one game's work lives, which upscaler backend to
use and which adapter knows the game's formats. The core never names a game, a path or a format of its own.

A project file is JSON (example: docs/project.example.json). Keys (the first six as in hd2d-tool's core/project.py,
so one project file can serve both):
  title       shown on review pages
  work        the game's local work folder (outside git; everything derived from the game lives there)
  upscaler    {"exe": the NCNN runner (realesrgan-ncnn-vulkan), "models": folder of NCNN .param/.bin,
               "backend": "ncnn" (the only one in WWHD's copy), "gpu": a Vulkan device number}
  samples     bake-off sample names; "tiny" (default 64): max side for 4x bake-off runs
  categories  {category: default model key} for bulk runs, in report order
  adapter     the game adapter: a Python file, or a folder whose adapter.py has the hooks (optional)
  game        the adapter's own settings (paths to the game's files and build), resolved by the adapter
  texconv     the DDS encoder (DirectXTex texconv.exe)
Relative paths are read from the project file's folder.

Adapter hooks (all optional; a missing one means the core's plain default):
  pack_image(visual_rgba, row) -> RGBA array   an upscaled "as seen" image put back into the game's own channel order
  gpu_bytes_per_pixel(row) -> float           what the game keeps on the GPU now, per texel (memory estimates)
  channels(row) -> int                         channels a texture really uses (1, 2 or more)
  dds_format(row) -> ("bc7" | "bc4" | "bc5" | "rgba8", srgb 0/1)   the encoder's target for a texture

The project is found from --project PATH (taken out of argv), else SW2UP_PROJECT, else HD2D_PROJECT.
"""
import importlib.util
import json
import os
import sys


class Project:
    def __init__(self, path):
        path = os.path.abspath(path)
        self.path = path
        base = os.path.dirname(path)
        with open(path, encoding="utf-8") as f:
            d = json.load(f)
        self.raw = d

        def resolve(p):
            return p if os.path.isabs(p) else os.path.normpath(os.path.join(base, p))

        self.resolve = resolve
        self.title = d.get("title", "HD art")
        self.work = resolve(d["work"])
        up = d.get("upscaler", {})
        self.exe = resolve(up["exe"]) if "exe" in up else None
        self.models_dir = resolve(up["models"]) if "models" in up else None
        self.backend_kind = up.get("backend", "ncnn")
        self.gpu = up.get("gpu")
        self.texconv = resolve(d["texconv"]) if "texconv" in d else None
        self.sample_names = list(d.get("samples", []))
        self.tiny = int(d.get("tiny", 64))
        self.categories = dict(d.get("categories", {}))
        self.game = {k: (resolve(v) if isinstance(v, str) and (v.startswith(".") or ":" in v or "/" in v or "\\" in v)
                         else v) for k, v in d.get("game", {}).items()}
        self.adapter = None
        if d.get("adapter"):
            a = resolve(d["adapter"])
            if os.path.isdir(a):
                a = os.path.join(a, "adapter.py")
            spec = importlib.util.spec_from_file_location("sw2up_adapter", a)
            self.adapter = importlib.util.module_from_spec(spec)
            if os.path.dirname(a) not in sys.path:
                sys.path.insert(0, os.path.dirname(a))
            spec.loader.exec_module(self.adapter)

    def at(self, *parts):
        """a path inside the work folder"""
        return os.path.join(self.work, *parts)

    def hook(self, name):
        return getattr(self.adapter, name, None) if self.adapter else None

    def backend(self):
        from sw2upscale import backends
        return backends.NcnnBackend(self.exe, self.models_dir, gpu=None if self.gpu is None else int(self.gpu))


_current = None


def find_project(argv=None):
    """--project PATH from argv (removed from it), else SW2UP_PROJECT, else HD2D_PROJECT; loaded once"""
    global _current
    argv = sys.argv if argv is None else argv
    path = None
    for i, a in enumerate(argv):
        if a == "--project" and i + 1 < len(argv):
            path = argv[i + 1]
            del argv[i:i + 2]
            break
        if a.startswith("--project="):
            path = a.split("=", 1)[1]
            del argv[i]
            break
    if _current is not None and path is None:
        return _current
    path = path or os.environ.get("SW2UP_PROJECT") or os.environ.get("HD2D_PROJECT")
    if not path:
        sys.exit("no project: give --project <project.json> or set SW2UP_PROJECT (see sw2upscale/project.py)")
    os.environ["SW2UP_PROJECT"] = os.path.abspath(path)  # (worker processes find the same one)
    _current = Project(path)
    return _current

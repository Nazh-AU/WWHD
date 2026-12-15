# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (core); code only, no game data.
"""Core (game-agnostic): the upscaler backend. A backend runs one model over a folder of images:
    backend.run(model, src_dir, dst_dir, model_scale)   every <name>.png in src_dir -> dst_dir/<name>.png
Everything else (padding, colour/alpha split, recombining, checks, mips, encoding) stays in the core.

- NcnnBackend: realesrgan-ncnn-vulkan (official Real-ESRGAN release) through Vulkan; models are NCNN .param/.bin
  pairs. gpu: None (the program's own choice) or a Vulkan device number (the 20220424 release has no CPU mode).
(WWHD's copy: the private repository's other backends are left out.)
make(spec) builds one from a dict: {"kind": "ncnn", "exe": ..., "models": ..., "gpu": ...}.
"""
import os
import subprocess


class NcnnBackend:
    kind = "ncnn"

    def __init__(self, exe, models_dir, tile=0, gpu=None):
        self.exe, self.models_dir, self.tile, self.gpu = exe, models_dir, tile, gpu
        if not exe or not os.path.exists(exe):
            raise FileNotFoundError(f"realesrgan-ncnn-vulkan not found: {exe}")

    def run(self, model, src_dir, dst_dir, model_scale):
        os.makedirs(dst_dir, exist_ok=True)
        cmd = [self.exe, "-i", src_dir, "-o", dst_dir, "-n", model, "-s", str(model_scale), "-m", self.models_dir,
               "-f", "png"]
        if self.tile:
            cmd += ["-t", str(self.tile)]
        if self.gpu is not None:
            cmd += ["-g", str(self.gpu)]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError(f"{model}: {r.stderr[-500:]}")
        missing = [f for f in os.listdir(src_dir) if f.endswith(".png") and not os.path.exists(os.path.join(dst_dir, f))]
        if missing:
            raise RuntimeError(f"{model}: no output for {len(missing)} images, e.g. {missing[:3]}")


def make(spec):
    kind = spec.get("kind", "ncnn")
    if kind == "ncnn":
        gpu = spec.get("gpu")
        return NcnnBackend(spec["exe"], spec["models"], int(spec.get("tile", 0)), None if gpu is None else int(gpu))
    raise ValueError(f"unknown backend kind {kind!r}")

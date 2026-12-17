# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL
# was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
# From sw2-upscale dd3a066 (WWHD adapter); code only, no game data.
"""WWHD adapter: every path it needs, from the project file (the work folder's wwhd.project.json; see
docs/project.example.json). Nothing here is derived from the game: the game's files and the work folder are named by
the project file only.
  game.content   the extracted title's content folder (read only)
  game.repo      the WWHD repository: tools/shaderprep.py (Yaz0, SARC), tools/switch/wwhd_debug.py, the runtime's
                 sources (texdump.cpp builds against its Cemu AddrLib)
  game.texdump   texdump.exe, built from this folder's texdump.cpp (README.md)
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)  # (tools/hdpack: the sw2upscale package's parent)
for p in (ROOT, HERE):
    if p not in sys.path:
        sys.path.insert(0, p)

from sw2upscale.project import find_project  # noqa: E402

PROJECT = find_project()
UP = PROJECT.work
GAME = PROJECT.game.get("content", "")
REPO = PROJECT.game.get("repo", "")
REPO_TOOLS = os.path.join(REPO, "tools")
SWITCH_TOOLS = os.path.join(REPO, "tools", "switch")
TEXDUMP = PROJECT.game.get("texdump", "")
EXE = PROJECT.exe
MODELS_DIR = PROJECT.models_dir
TEXCONV = PROJECT.texconv

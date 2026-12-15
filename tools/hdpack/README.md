# tools/hdpack: setup's HD textures step

Setup's optional step 7 (`tools/setup/setup.ps1`) makes the HD 2D art pack (menus, map, icons, HUD, on-screen text,
2D effects; twice the resolution) on the player's own PC from the player's own game files. We never distribute
packs: no pack, picture, model or list made from the game is in this repository, and `tools/release/guard.py` refuses
them here (`test_hdpack.py` checks it).

## What runs

`hdpack.py build` (setup passes the folders):

1. **Read the 2D textures** from the game: `wwhd/extract.py` (layouts, fonts, the scene wipe) and `wwhd/particles.py`
   (the effects' sprites in `Common/Particle/Particle.szs`), keyed as the runtime keys them (`wwhd/texdump.cpp`,
   built by setup with the runtime's own address library).
2. **Upscale** at 2x with realesr-animevideov3 (model A), colour and alpha apart (`sw2upscale/runner.py`), through
   the official realesrgan-ncnn-vulkan (any graphics chip with a working Vulkan driver, built-in graphics included; the
   program has no CPU path).
3. **Match colours** to the originals (`sw2upscale/colourmatch.py`, `wwhd/bulk.py`).
4. **Quick checks** (`sw2upscale/audit.py`) and the pack rules (`wwhd/wwhd_packspec.py`): noise patterns and thin
   strokes that change colour keep the original.
5. **Encode** DDS (BC7, BC4, BC5; mips where the original has them) with texconv, each decoded back and compared
   (`sw2upscale/encode.py`).
6. **pack.json** (format, model, scale, tool commit, the game's title id and version, date) and **crc.txt** (one
   line per file: CRC-32, size, name) next to the DDS files.

Every texture's result is stamped (`stamps.json` in the work folder: the original's bytes, the model, the scale,
the settings), so a second run only redoes what changed or was interrupted. `--rebuild` starts over.

`hdpack.py trial` is setup's device check: the upscaler on a picture the script draws (no game data), timed twice
(a tiny one for the program's start, a bigger one for its speed), on every Vulkan device the upscaler lists (a
graphics card or the processor's built-in graphics). The fastest that works is kept, and setup passes its number to
`build --gpu`; with none, setup says why and skips.

## Folders (all under `build/`, never in git)

| folder | what |
|---|---|
| `build/hdtools/` | downloaded `realesrgan/` and `texconv/`, built `texdump/` |
| `build/hd/` | the work folder: dumps, upscaled pictures, reports, stamps (about 2 GB) |
| `build/sd/switch/wwhd/hd2d/2x/` | the pack, copied to the SD card with the rest |

## Where the code comes from

`sw2upscale/` (the game-agnostic core) and `wwhd/` (the Wind Waker HD adapter) are copied from the owner's private
HD art tooling (sw2-upscale), code only, under MPL 2.0 with a notice in each file. Left out on purpose: the model
tuning, the CUDA worker, the review and capture pages, the bake-off, other games' adapters and model notes.
`hdpack.py`, `wwhd/particles.py` and the trimmed `wwhd/bulk.py` were written for setup.

## Tests

`python tools/hdpack/test_hdpack.py`: code only and notices; the guard rule; the trial picture; the stamps.

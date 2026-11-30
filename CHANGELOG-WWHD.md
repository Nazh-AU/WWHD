# WWHD changelog

What changed in each version of this fork (WWHD). `CHANGELOG.md` next to this file is the upstream project's
changelog (ZeldaWWHDRecomp), kept as it comes with each upstream sync.

Frame rates below were measured in handheld on one Switch 2, at 1080p with the 120 fps setting, unless a line says
otherwise. Your numbers will differ by spot and by session.

## v0.2.0 (1 December 2026)

### Frame rate and smoothness

- **No more poor sessions.** Some starts of the game ran noticeably worse for the whole session (Forbidden Woods at
  75 to 79 fps instead of 91), with nothing changed. The cause was two of the game's threads handing work to each
  other: the one waiting for its turn kept losing the race. The waiting thread is now handed its turn directly. Over
  6 starts each: before, 3 of 6 were poor (84.4 fps on average); now 0 of 6 (90.6 fps on average), and far fewer
  steps drop to fewer in-between frames.
- **Shadow flicker fix only where it's needed.** The fix for flickering shadows at high frame rates made the game wait
  for the drawing every frame, which did cost frame rate. A play check at Windfall at night, the Forsaken Fortress
  searchlights, Dragon Roost Cavern and the Forbidden Woods found the flicker only in Beedle's shop ship, so the fix
  is now on there and off everywhere else. Outset village: 54.2 -> 59.3 fps, with more even frames. Forbidden Woods:
  90.9 -> 91.9 fps.
- **Faster drawing: the copy helper is off.** A helper thread that copied vertex data for the renderer ran too seldom
  to help, and waking it cost the render thread more than it saved. It is now off by default on the Switch 2: the
  render thread takes about 0.8 ms less per frame at Outset village (14.33 instead of 15.12 ms, 5% faster).

### Picture

- **Resolution by name: 720p, 900p or 1080p** (Video tab). The 3D scene's resolution is chosen by name. The picture
  on screen is always the Switch 2's native 1920x1080, and the HUD is always drawn at 1920x1080, also at 720p and
  900p and in Off-TV play (the GamePad picture). Nothing is drawn larger than the screen any more (1080p used to draw a
  2880x1620 picture and shrink it). A saved setting the menu no longer offers moves to the nearest level.
- **New: Sharpening: Off, Low, Medium or High** (Video tab). Crisper detail in the 3D world at any resolution,
  1080p included; the HUD is left as it is. It costs about 0.5 ms of GPU time a frame at every level; in play at
  Dragon Roost Cavern no frame-rate difference was seen. Off by default; the right level is a matter of taste.
- **FSR 1 moved to the Dev tab.** Its sharpening is replaced by the new Sharpening option. Its upscaling only works
  on a picture smaller than the screen, and both the TV and the GamePad picture now reach the screen at 1920x1080,
  so in normal play it does nothing (it was seen once, on a single smaller frame around a loading moment). A proper
  upscaler choice is planned.
- **Edge smoothing (FXAA) and Sharpening do less work on the CPU**, so the render thread spends less time on them
  (Forbidden Woods: about 0.1 ms a frame less with either on).
- **Screenshots at 1080p work.** They failed at the highest resolution, because the picture was larger than the
  screenshot copy could hold. The picture is now 1920x1080, and the copy's memory is set up once at start.

### Mods

- **No letterbox for the grappling hook.** With "Letterbox while targeting" unticked, the bars no longer appear while
  aiming, launching or swinging on the grappling hook. The bow, hookshot and boomerang use the same aiming bars and
  should be covered too, but are not tested yet. If bars still appear somewhere, the log now says which camera
  mode and state caused them (`[letterbox] bars kept`), so the case can be added.

### For testers and developers

- `[dev]` switches: `WWHD_SHADOW_RSYNC` now means `=0` the shadow flicker fix off everywhere, `=1` on everywhere
  (the old behaviour); without it, on in Beedle's shop only. `WWHD_UBO_HANDOFF=0` turns off the poor-session fix.
  `WWHD_DK_ASYNC_COPY=1` turns the copy helper back on.
- Debug server: `reload` restarts the game through the homebrew loader (no R held under kaiHEN), so `deploy` and the
  performance tests run hands-free; `sharpen 0-3` and `res [scale] [dyn 0|1]` change sharpening and the internal
  resolution live (not saved); `wwhd_debug.py pull` copies the session logs and kaiHEN's report into `build\logs`.
- New diagnostics, all off by default: the GPU passes report lists non-draw work and the swapchain wait on their own
  lines; `WWHD_RENDER_LAG=1` (how far the render thread runs behind the game); `WWHD_LATE_READ_DIAG=1|2|3` (data the
  GPU reads after the game changed it); the profiler samples the game's worker threads too.

## v0.1.1 (29 November 2026) and v0.1.0

The first versions: the fixes, frame rate work and settings described in [README.md](README.md).

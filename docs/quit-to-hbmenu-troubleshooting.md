# Quit to hbmenu: troubleshooting notes

Written 2026-11-24 (Melbourne), after the "crash on the 8th launch" hunt. Keep this for the next time a quit or
relaunch problem turns up.

## How the quit works now

Quit returns to kaiHEN's homebrew loader (ounce-hbloader), which shows hbmenu again. This is the default whenever a
loader started the game. `WWHD_QUIT_LOADER=0` in `settings.ini` `[dev]` closes the title through the system instead
(that goes to the HOME Menu). A build started as a title of its own (an NSO, no loader) always closes that way.

The key fact: **under the loader the process outlives the program.** Anything a launch leaves open (a thread, a
service session, a file, a memory mapping) is still there for the next launch, and the one after. Leaks add up
across launches in one hbmenu session and only show after several.

What the quit does, in order (gfx/deko/backend.cpp `quit_to_loader`, then `__libnx_exit`):

1. Every guest thread ends itself (threads.cpp `quit_guest_threads`), then the render thread parks and ends.
2. The GPU goes: swapchain, every deko3d memory block, queue, device, deko3d's own GPU session (its atexit
   handler, which `_exit` would skip), and nvdrv however many times it was opened.
3. Audio stops, the host threads end (copy thread, scheduler tick, log writer), every open file is closed, and
   the guest memory is given back.
4. libnx's exit, step by step: display layer, GPU sync session (and the GSV root, made sure of), time, input,
   applet, ended thread stacks, sm, then each service this program opens (apm, **the 3 clock sessions**, clkrst,
   pcv, setsys, set, audout, lbl, caps:sc, vi, nvfence, nvmap, nvdrv), then the SD card and fs, then back to
   the loader.

Each step writes a `[quit] ...` line straight to the log, so a quit that hangs or crashes shows the last step
it reached. A good quit ends with:
`[quit] libnx exit: closing the SD card and fs, then handing back to the loader (the log ends here)`

## The two leaks we found

| Symptom | Cause | Fix |
|---|---|---|
| Crash 2162-0002 after 8 or 9 quits, before the log opens | The file system session was never closed: one more per launch until `fsInitialize` failed | fs and the SD card closed last in `__libnx_exit` |
| Crash 2162-0002 on exactly the 8th launch, about 5 s in (title screen load) | The stats line's "clocks:" opens 3 `ClkrstSession`s (CPU, GPU, memory). `clkrstExit()` closes only the service's own session, never these, so 3 leaked per launch; the 8th launch died opening them | `close_clock_sessions()` in backend.cpp, run before `clkrstExit` |

Lesson: libnx `xxxExit()` closes a service's main session only. Anything opened *from* it (`clkrstOpenSession`,
sub-sessions, events, handles a call returns) needs its own close. Under a loader nothing cleans it up for you.

## Symptoms that point to a per-launch leak

- It works for N launches and fails on launch N+1, **at the same launch number every time**, whatever else you
  change (settings, timing, what you did in game).
- It fails at the same moment in that launch (look for what the program first does at that moment: here, the
  first 5-second stats block).
- Error 2162-0002 with no crash report of our own, no fatal line, no abort line: the process is killed from
  outside or by a failed system call, not by our code.
- Memory, GPU addresses and thread counts look identical every launch. Those were all red herrings here.

If it fails at launch 8, think "something opened 3 times per launch" or similar; divide the session limit by
the launch count.

## The method that found it

Testing switches one at a time (render-target compression, the copy thread, ...) cost hours and proved nothing.
What worked:

1. **A log that survives the crash.** The session log is written by a thread every 250 ms; a crash loses its
   last second (the file ends in junk). A small file opened, appended and closed for every line survives
   (`crash_notes.txt`). Mirror every log line into it during the window where the crash happens.
2. **Fine-grained heartbeats.** A watchdog line every 50 ms in that window (swaps, render thread state, GPU
   fences) shows exactly when it died.
3. **Catch every way to die.** Wrap `svcBreak` and `diagAbortWithResult` at link time (`-Wl,--wrap=...`) and
   write the caller's ELF offset and result to the notes file first. Here none fired, which itself said "killed
   from outside".
4. **Compare the last line of a good launch with the bad one.** Launch 8 stopped exactly between the stats
   block's "async copies" line and its "clocks:" line. That one line pointed straight at the clock sessions.
5. **Launch counting.** Note each launch with a header line (`--- launch <time> ---`) so you can count them.

All of this diagnostic code was removed in the clean-up, but it is kept as a patch next to this note:
`quit-diagnostics.patch` (reverse of the clean-up; file names are flat, apply by hand to
cmake/SwitchPort.cmake and, under runtime/src: core.cpp, main.cpp, platform/core_switch.cpp,
platform/core_switch.h, platform/main_switch.cpp, platform/host.h, platform/sm_session_switch2.c,
platform/audio_out_switch.cpp, gx2/gx2_core.cpp, gfx/deko/backend.cpp). It holds:

- `crash_notes.txt` writer (`switch_crash_note`), the log mirror, the watchdog's 50 ms beats and launch headers
- `svcBreak` / `diagAbortWithResult` wraps, `[fatal]` and crash report copies into the notes file
- `boot_steps.txt` (launch steps before the session log opens)
- the loader check (what ounce-hbloader checks at hand-back: threads it cannot find, stack mirrors, the 32
  parked-thread limit) and the memory map dump at quit
- hbmenu's display steps probe (gsv / nv / VI2 layer, done and undone) and the GSV root probe
- the launch resources line (memory in use, fs session handle)
- the thread registry with names per handle, the freeze / stack-release experiments, quit test points
  (`WWHD_QUIT_TEST_BOOT`), `WWHD_QUIT_RESTART`, `WWHD_QUIT_CLOSEALL` and the sm session swap

## Quick checks for a future quit problem

1. Does the log end with "handing back to the loader"? If not, the last `[quit]` line is where it stopped.
2. Does it fail on the same launch number every time? Then it is a leak: list everything opened per launch and
   check each has a matching close at quit (search for `Initialize`, `Open`, `Create`, `Acquire`).
3. Does hbmenu come up black or not at all? Suspect the GPU side: GSV root, nv, deko3d's atexit session.
4. Does the loader say "There was a problem"? Suspect threads left running (the loader parks at most 32) or
   memory left in an odd state (uncached blocks, guest page 0 permissions).
5. Look at `sdmc:/kaihen/nro-cleanup.txt` straight after a bad quit, before launching anything else: the loader
   rewrites it on the next launch.

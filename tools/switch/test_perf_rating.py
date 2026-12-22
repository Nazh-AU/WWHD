#!/usr/bin/env python3
# The performance overlay's smoothness rating against frame times recorded on the console (tools/switch/testdata/
# perf_rating/: one frame time in ms a line, or a frame's hand-over and GPU finish in ms a line, timed as the renderer
# does: perf_overlay/shown_time.h), and against two made-up GPU cases (GPU_CASES below). Builds perf_rating_test.cpp with the overlay's brain
# (runtime/src/perf_overlay/sw2_perf_readout.cpp) using the host's g++ (CXX), reads each recording through it and
# checks every reading (after the first 3 s window) against the frames of its own 3 s window:
#   - a window with real switching between 90 and 60 fps (frames of both cadences, the fewer of them over 1% of the
#     window: Steady's own allowance) must not read Steady;
#   - a recording marked steady must read Steady in every window, and have no window with switching (else it is not
#     a steady recording);
#   - a recording with a share given must read one of the ratings given in at least that share of its readings.
#   python3 tools/switch/test_perf_rating.py
import os, re, subprocess, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DATA = ROOT / "tools/switch/testdata/perf_rating"
FAST, SLOW = 13.0, 15.0  # ms: a 90 fps frame is ~11.07, a 60 fps one ~16.57 (the 120 setting, handheld)
# file: "steady", or (the ratings allowed, the share of readings that must have one of them)
EXPECT = {
    # Windfall at the 120 setting, handheld, round 2 (21 Dec D lines) and round 3 (22 Dec G lines): smooth to the eye
    # (the owner, 22 Dec 2026)
    "windfall_handover_20261222.txt": "steady",
    "windfall_20261222b.txt": "steady",
    "sea_20261222.txt": "steady",
    # an even 60 fps (2 frames per game update): Steady is right
    "outset_60fps_20261222.txt": "steady",
    "windfall_after_testload_20261222.txt": "steady",
    # the test load: the pacer switching between 90 and 60 (every switching window must not read Steady)
    "windfall_testload_2ms_20261222.txt": ({"Small hitches", "Uneven", "Stuttering"}, 0.0),
    # round 2's 30 s timed at the render thread's present, as the overlay did before: the logic frame 14.8 ms after
    # the one before it, the in-between ones 9.3: Uneven (what it reported, wrongly for the screen)
    "windfall_present_20261222.txt": ({"Uneven", "Stuttering"}, 0.9),
    # Hyroom (round 4): 90 held, 8% of frames finished on the GPU over a refresh after their hand-over, by at most
    # 5.4 ms beyond it. With the whole GPU finish taken past a refresh it read Small hitches throughout (false: the
    # GPU-finish gaps had no frame of 15 ms or more or under 7); timed by the excess: Steady
    "hyroom_gpu_20261222.txt": "steady",
}
# made-up GPU cases at a steady 90 (hand-overs 11.07 ms apart, +-0.25): name: (GPU finish after the hand-over, what it
# must read)
#   hover: the GPU finish wanders around one refresh (7.3 to 9.4 ms after the hand-over): Steady throughout
#   late: as hover, and every 25th frame finished 8.5 ms beyond the refresh (16.8 ms after its hand-over): not Steady
GPU_CASES = {
    "gpu_hover": (lambda i, rnd: 7.3 + 2.1 * rnd.random(), "steady"),
    "gpu_late": (lambda i, rnd: 8.333 + 8.5 if i % 25 == 12 else 7.3 + 2.1 * rnd.random(), ({"Small hitches", "Uneven", "Stuttering"}, 1.0)),
}


def frames(path):
    """the hand-over intervals (switching is judged at the hand-over)"""
    rows = [l.split() for l in path.read_text().splitlines() if l.strip() and not l.startswith("#")]
    if rows and len(rows[0]) == 2:
        h = [float(r[0]) for r in rows]
        return [b - a for a, b in zip(h, h[1:])]
    return [float(r[0]) for r in rows]


def make_gpu_cases(folder):
    import random
    out = {}
    for name, (lead, want) in GPU_CASES.items():
        rnd = random.Random(7)
        t, lines = 0.0, []
        for i in range(2800):  # ~31 s
            t += 11.07 + (rnd.random() - 0.5) * 0.5
            lines.append(f"{t:.3f} {t + lead(i, rnd):.3f}")
        p = Path(folder) / f"{name}.txt"
        p.write_text("\n".join(lines) + "\n")
        out[name] = (p, want)
    return out


def switching(iv, end_ms):
    """the window's fast (90 fps) and slow (60 fps) frames, and whether that is real switching"""
    t, fast, slow, n = 0.0, 0, 0, 0
    for x in iv:
        t += x
        if t > end_ms + 1e-6:
            break
        if t > end_ms - 3000 and x <= 250:
            n += 1
            fast += x < FAST
            slow += x >= SLOW
    return fast, slow, n, min(fast, slow) * 100 > n


def main():
    cxx = os.environ.get("CXX", "g++")
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "perf_rating_test.exe"
        src = ROOT / "runtime/src/perf_overlay"
        r = subprocess.run([cxx, "-std=c++17", "-O2", "-Wall", "-Werror", f"-I{src}", str(ROOT / "tools/switch/perf_rating_test.cpp"),
                            str(src / "sw2_perf_readout.cpp"), "-o", str(exe)], capture_output=True, text=True)
        if r.returncode:
            print(r.stdout + r.stderr)
            return 1
        failed = 0
        cases = {p.name: (p, None) for p in DATA.glob("*.txt")}
        for name, (p, want) in make_gpu_cases(tmp).items():
            cases[name] = (p, want)
            EXPECT[name] = want
        for name in sorted(cases):
            path = cases[name][0]
            if name not in EXPECT:
                print(f"FAIL {name}: no expectation")
                failed += 1
                continue
            iv = frames(path)
            out = subprocess.run([str(exe), str(path), "120", "3"], capture_output=True, text=True).stdout
            readings = [(float(m[1]), m[2]) for m in re.finditer(r"^R ([\d.]+) ([A-Za-z ]+)\|", out, re.M)]
            counts = {}
            for _, rating in readings:
                counts[rating] = counts.get(rating, 0) + 1
            sw = [(end, rating) + switching(iv, end) for end, rating in readings]
            switch_windows = [x for x in sw if x[5]]
            missed = [x for x in switch_windows if x[1] == "Steady"]
            want = EXPECT[name]
            why = []
            if not readings:
                why.append("no readings")
            if missed:
                why.append(f"{len(missed)} windows with switching read Steady (first at {missed[0][0] / 1000:.1f} s: "
                           f"{missed[0][2]} fast, {missed[0][3]} slow of {missed[0][4]})")
            if want == "steady":
                if counts.get("Steady", 0) != len(readings):
                    why.append("not Steady throughout")
                if switch_windows:
                    why.append(f"{len(switch_windows)} windows with switching in a steady recording")
            else:
                allowed, share = want
                good = sum(v for k, v in counts.items() if k in allowed)
                if good < share * len(readings):
                    why.append(f"under {share:.0%} {' or '.join(sorted(allowed))}")
            failed += bool(why)
            summary = ", ".join(f"{k} {v}" for k, v in sorted(counts.items()))
            print(f"{'FAIL' if why else 'PASS'} {name}: {len(readings)} readings ({summary}); windows with 90/60 switching "
                  f"{len(switch_windows)}, of them Steady {len(missed)}" + (f": {'; '.join(why)}" if why else ""))
        print("PASS" if not failed else f"FAIL ({failed})")
        return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

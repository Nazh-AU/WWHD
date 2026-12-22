#!/usr/bin/env python3
# The performance overlay's brain and its box are shared with the other Switch 2 ports. Their master copy is kept in
# a separate shared library (src/sw2_perf_readout.hpp/.cpp, src/sw2_perf_box.hpp/.cpp,
# tests/perf_readout/perf_readout_test.cpp, and the box's text renderer third_party/stb/stb_truetype.h there). This
# repository keeps copies of those files, taken at the library commit pinned in tools/switch/perf_readout.ref.
#
# The copies are the library's files byte for byte, except one sentence: the first sentence of each file's second
# line, which in the library names the library, and here says "Master copy kept in a separate shared library (pinned
# commit <the first 12 characters of the pinned commit>)." This script says whether the copies still match (exit 0)
# or which differ (exit 1), that sentence included. stb_truetype.h (not the library's own) is copied unchanged.
#
# To change the brain or the box: change it in the library, run its tests there and commit; copy the files here; put
# the new commit in perf_readout.ref and in the copies' second line.
#
#   python3 tools/switch/check_perf_readout.py [--lib PATH]
#     PATH: a checkout of the library (any branch: the commit is read from its git objects); else the environment
#     variable WWHD_SHARED_LIB; else the first line of build/shared_lib_path.txt (build/ is not in git)
import argparse, json, os, re, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PAIRS = [  # (library path, this repository's copy)
    ("src/sw2_perf_readout.hpp", "runtime/src/perf_overlay/sw2_perf_readout.hpp"),
    ("src/sw2_perf_readout.cpp", "runtime/src/perf_overlay/sw2_perf_readout.cpp"),
    ("src/sw2_perf_box.hpp", "runtime/src/perf_overlay/sw2_perf_box.hpp"),
    ("src/sw2_perf_box.cpp", "runtime/src/perf_overlay/sw2_perf_box.cpp"),
    ("tests/perf_readout/perf_readout_test.cpp", "tools/switch/perf_readout_host_test.cpp"),
    ("third_party/stb/stb_truetype.h", "runtime/src/third_party/stb/stb_truetype.h"),
]
UNCHANGED = {"third_party/stb/stb_truetype.h"}  # copied as it is (no pin sentence)
FIRST_SENTENCE = re.compile(rb"^// .*?\. ")  # up to the first full stop followed by a space


def library_dir(arg):
    if arg:
        return Path(arg)
    if os.environ.get("WWHD_SHARED_LIB"):
        return Path(os.environ["WWHD_SHARED_LIB"])
    f = ROOT / "build/shared_lib_path.txt"
    if f.exists() and f.read_text().strip():
        return Path(f.read_text().splitlines()[0].strip())
    return None


def compare(lib_bytes, ours_bytes, commit):
    """None if they match, else why not."""
    theirs, mine = lib_bytes.split(b"\n"), ours_bytes.split(b"\n")
    if len(theirs) != len(mine) or len(mine) < 2:
        return "a different number of lines"
    want = f"// Master copy kept in a separate shared library (pinned commit {commit[:12]}). ".encode()
    if not mine[1].startswith(want):
        return f"its second line does not start with: {want.decode().strip()}"
    m = FIRST_SENTENCE.match(theirs[1])
    if not m:
        return "the library's second line has no first sentence"
    if theirs[1][m.end():] != mine[1][len(want):]:
        return "its second line differs after the first sentence"
    for i, (a, b) in enumerate(zip(theirs, mine)):
        if i != 1 and a != b:
            return f"line {i + 1} differs"
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--lib")
    args = ap.parse_args()
    commit = json.loads((ROOT / "tools/switch/perf_readout.ref").read_text())["commit"]
    lib = library_dir(args.lib)
    if lib is None or not lib.exists():
        sys.exit("the library's checkout was not found: give --lib PATH, set WWHD_SHARED_LIB, "
                 "or put its path in build/shared_lib_path.txt")
    bad = 0
    for theirs, ours in PAIRS:
        r = subprocess.run(["git", "-C", str(lib), "show", f"{commit}:{theirs}"], capture_output=True)
        if r.returncode:
            sys.exit(f"cannot read {theirs} at {commit[:8]} in {lib}: {r.stderr.decode(errors='replace').strip()}")
        mine = (ROOT / ours).read_bytes()
        why = (None if r.stdout == mine else "not the same bytes") if theirs in UNCHANGED else compare(r.stdout, mine, commit)
        print(f"{'same' if why is None else 'DIFFERS'}: {ours} (library {theirs} at {commit[:8]})"
              + ("" if why is None else f": {why}"))
        bad += why is not None
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())

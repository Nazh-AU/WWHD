#!/usr/bin/env python3
"""Tests for main_profile.py's hitch-file reading: the counter's rate from the file's "tickhz" line, estimated from
the markers when a file has none, or given with --tick-hz; and the frame lengths it gives.

  python3 tools/switch/test_main_profile.py
"""
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import main_profile as mp  # noqa: E402


def hitch_file(folder, name, hz, frames_ms, tickhz_line=True, rounds_per_ms=0.98):
    """a hitch file like the console's: two threads, then per frame a marker (start, end, frame, rounds) and one
    sample per thread"""
    path = os.path.join(folder, name)
    head = b"WWHDSAMP1 2\ngame\nrender\nbase 8000000\n" + (b"tickhz %d\n" % hz if tickhz_line else b"")
    body, t = b"", 1_000_000_000
    for i, ms in enumerate(frames_ms):
        start, end = t, t + int(ms * hz / 1000)
        rounds = max(1, int(ms * rounds_per_ms))
        body += struct.pack("<II4Q", mp.MARKER, 4, start, end, 100 + i, rounds)
        for thread in (0, 1):
            body += struct.pack("<II2Q", thread, 2, 0x8001000 + thread, 0x8002000)
        t = end + int(5 * hz / 1000)
    with open(path, "wb") as f:
        f.write(head + body)
    return path


class TickRateTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        mp.HEADER_TICK_HZ.clear()

    def windows(self, path, override=None):
        tags, base, samples = mp.read_samples(path)
        hz, source = mp.tick_rate(path, samples, override)
        return tags, base, hz, source, mp.hitch_windows(samples, hz)

    def test_rate_from_the_file(self):
        path = hitch_file(self.dir, "a.samples", 31_250_000, [14.0, 17.5])
        tags, base, hz, source, wins = self.windows(path)
        self.assertEqual((tags, base, hz), (["game", "render"], 0x8000000, 31_250_000))
        self.assertIn("the file", source)
        self.assertEqual([round(w[1], 3) for w in wins], [14.0, 17.5])
        self.assertEqual([len(w[3]) for w in wins], [2, 2])  # the samples stay with their frame

    def test_original_switch_rate_from_the_file(self):
        path = hitch_file(self.dir, "b.samples", 19_200_000, [41.0])
        self.assertEqual(round(self.windows(path)[4][0][1], 3), 41.0)

    def test_switch2_file_without_the_line_is_estimated(self):
        # the files written before 22 Dec 2026: no tickhz line; 19.2 MHz would read 14 ms as 22.8 ms
        path = hitch_file(self.dir, "c.samples", 31_250_000, [14.0, 15.0, 17.6, 24.0], tickhz_line=False)
        _, _, hz, source, wins = self.windows(path)
        self.assertEqual(hz, 31_250_000)
        self.assertIn("estimated", source)
        self.assertEqual([round(w[1], 2) for w in wins], [14.0, 15.0, 17.6, 24.0])

    def test_original_switch_file_without_the_line_is_estimated(self):
        path = hitch_file(self.dir, "d.samples", 19_200_000, [40.0, 418.0], tickhz_line=False)
        self.assertEqual(self.windows(path)[2], 19_200_000)

    def test_the_option_wins(self):
        path = hitch_file(self.dir, "e.samples", 31_250_000, [14.0])
        _, _, hz, source, wins = self.windows(path, override=19_200_000)
        self.assertEqual((hz, source), (19_200_000, "--tick-hz"))
        self.assertAlmostEqual(wins[0][1], 14.0 * 31.25 / 19.2, places=2)

    def test_no_rate_and_no_rounds_stops(self):
        path = hitch_file(self.dir, "f.samples", 31_250_000, [14.0], tickhz_line=False, rounds_per_ms=0)
        with open(path, "r+b") as f:  # rounds 0 in the marker: nothing to estimate from
            data = bytearray(f.read())
            at = data.index(struct.pack("<I", mp.MARKER))
            struct.pack_into("<Q", data, at + 8 + 24, 0)
            f.seek(0)
            f.write(data)
        samples = mp.read_samples(path)[2]
        self.assertIsNone(mp.estimate_tick_hz(samples))
        with self.assertRaises(SystemExit):
            mp.tick_rate(path, samples)


if __name__ == "__main__":
    unittest.main()

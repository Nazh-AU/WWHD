// SPDX-License-Identifier: MPL-2.0
// Master copy kept in a separate shared library (pinned commit e2d5459d83b4). The performance overlay's brain (src/sw2_perf_readout.hpp) on a computer: the verdict, the
// smoothness rating, the hold against flicker, the corners and the words. Built and run by run_test.py (WWHD keeps a
// byte-identical copy as tools/switch/perf_readout_host_test.cpp, built against its own copy of the brain).
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>

#include "sw2_perf_readout.hpp"

using namespace sw2::perf;

static int g_failed = 0;
#define CHECK(c)                                                                \
    do {                                                                        \
        if (!(c)) {                                                             \
            std::fprintf(stderr, "%s:%d: FAILED %s\n", __FILE__, __LINE__, #c); \
            g_failed++;                                                         \
        }                                                                       \
    } while (0)
static bool near(float a, float b, float eps = 0.05f) { return std::fabs(a - b) <= eps; }

// `seconds` of frames `ms` apart from time t (updated), a reading every half second
static const Snapshot& run(Readout& r, double& t, double seconds, float ms, const Inputs& in) {
    const double end = t + seconds;
    while (t < end) {
        t += ms / 1000.0;
        r.add_frame(t, ms);
        if (r.due(t)) r.update(t, in);
    }
    return r.snapshot();
}

static Inputs windfall_120() {  // play.log lines 61-75 (ZeldaSW2, handheld, 120 setting): 60.0 fps
    Inputs in;
    in.target_fps = 120;
    in.lower_setting_fps = 60;
    in.update_ms = 12.5f;
    in.between_ms = 16.1f;
    in.logic_ms = 5.2f;  // (the Unbound profile's Windfall logic per update, 01_where_the_time_goes.md)
    in.render_ms = 13.4f;
    in.gpu_ms = 9.7f;
    in.pictures_per_update = 2;
    in.docked = 0;
    in.res_height = 1080;
    std::strcpy(in.flags[0].name, "Shadow and light sync");
    in.flags[0].on = 1;
    std::strcpy(in.flags[1].name, "HD pack 2x");
    in.flags[1].on = 0;
    return in;
}

int main() {
    // the struct an outside reader would check
    {
        Snapshot s;
        CHECK(s.version == kSnapshotVersion);
        CHECK(s.size == sizeof(Snapshot));
    }
    // 1. steady 60 at the 60 setting, everything fits: running at target, steady
    {
        Readout r;
        double t = 0;
        Inputs in;
        in.target_fps = 60;
        in.update_ms = 14, in.between_ms = 8, in.logic_ms = 5, in.render_ms = 9, in.gpu_ms = 10;
        const Snapshot& s = run(r, t, 4.0, 16.667f, in);
        CHECK(near(s.fps, 60.0f, 0.1f));
        CHECK(s.verdict == Verdict::kAtTarget);
        CHECK(s.smooth == Smooth::kSteady);
        CHECK(near(s.budget_ms, 16.667f, 0.01f));
        CHECK(near(s.game_thread_ms, 11.0f, 0.05f));  // (14 + 1 x 8) / 2
        CHECK(s.game_thread_load == Load::kFits);  // 11 of 16.7: 66%
        char b[32];
        fps_text(s, b, sizeof b);
        CHECK(std::string(b) == "60 fps");
    }
    // 2. Windfall at the 120 setting: 60 fps; the game thread is the fullest (15.2 of 8.3 ms), mostly the scene
    {
        Readout r;
        double t = 0;
        const Inputs in = windfall_120();
        const Snapshot& s = run(r, t, 4.0, 16.667f, in);
        CHECK(near(s.budget_ms, 8.333f, 0.01f));
        CHECK(near(s.pictures_per_update, 4.004f, 0.01f));                       // 120 / 29.97
        CHECK(near(s.game_thread_ms, (12.5f + 3.004f * 16.1f) / 4.004f, 0.02f));  // 15.2
        CHECK(near(s.part_ms[kGameLogic], 1.3f, 0.02f));                         // 5.2 / 4
        CHECK(s.game_thread_load == Load::kOver);
        CHECK(s.part_load[kGpu] == Load::kOver);  // 9.7 of 8.3
        CHECK(s.verdict == Verdict::kGameScene);
        CHECK(std::string(verdict_text(s.verdict)) == "Limited by: preparing the scene (game thread, CPU)");
        char line[512];
        log_line(s, line, sizeof line);
        std::printf("log line: %s\n", line);
        CHECK(std::strstr(line, "60 fps of 120 target; steady (0 of ") != nullptr);
        CHECK(std::strstr(line, "limited by: preparing the scene (game thread, CPU)") != nullptr);
        CHECK(std::strstr(line, "sending work to the graphics chip 13.4 ms, graphics (GPU) 9.7 ms; budget 8.3 ms") != nullptr);
        CHECK(std::strstr(line, "2 frames per game update; handheld; 1080p; on: Shadow and light sync") != nullptr);
        CHECK(std::strstr(line, "HD pack") == nullptr);  // off: not listed
    }
    // 3. the GPU over its budget, the threads fine: graphics (GPU)
    {
        Readout r;
        double t = 0;
        Inputs in;
        in.target_fps = 60;
        in.update_ms = 10, in.between_ms = 6, in.logic_ms = 4, in.render_ms = 8, in.gpu_ms = 21;
        const Snapshot& s = run(r, t, 4.0, 22.2f, in);  // 45 fps
        CHECK(s.verdict == Verdict::kGpu);
        CHECK(s.part_load[kGpu] == Load::kOver);
    }
    // 4. the render thread fullest; logic larger than the scene: those verdicts
    {
        Readout r;
        double t = 0;
        Inputs in;
        in.target_fps = 60;
        in.update_ms = 12, in.between_ms = 6, in.logic_ms = 8, in.render_ms = 17, in.gpu_ms = 9;
        CHECK(run(r, t, 4.0, 20.0f, in).verdict == Verdict::kRenderSubmit);
        Readout r2;
        double t2 = 0;
        in.update_ms = 30, in.between_ms = 4, in.logic_ms = 26, in.render_ms = 5;  // game thread 17 ms, logic 13
        CHECK(run(r2, t2, 4.0, 20.0f, in).verdict == Verdict::kGameLogic);
        Readout r3;  // no logic split (a port that does not measure it): the game thread
        double t3 = 0;
        in.logic_ms = -1;
        CHECK(run(r3, t3, 4.0, 20.0f, in).verdict == Verdict::kGameThread);
    }
    // 5. below the target with nothing at 90% of its budget: waiting on frame pacing
    {
        Readout r;
        double t = 0;
        Inputs in;
        in.target_fps = 120;
        in.update_ms = 9, in.between_ms = 5, in.logic_ms = 3, in.render_ms = 6, in.gpu_ms = 7;  // 6 / 6 / 7 of 8.3
        const Snapshot& s = run(r, t, 4.0, 11.1f, in);  // 90 fps
        CHECK(s.verdict == Verdict::kPacing);
        CHECK(s.part_load[kGpu] == Load::kFits);  // 7 of 8.3: 84%, just under amber (85%)
    }
    // 6. smoothness: 2 late frames of ~180 (1.1%): small hitches; 1: steady; one of 120 ms: stuttering; a 300 ms
    //    pause (a load): neither
    {
        Inputs in;
        in.target_fps = 60;
        auto window = [&](int lateFrames, float lateMs) {
            Readout r;
            double t = 0;
            run(r, t, 1.0, 16.667f, in);
            for (int i = 0; i < lateFrames; i++) {
                t += lateMs / 1000.0;
                r.add_frame(t, lateMs);
                run(r, t, 0.1, 16.667f, in);
            }
            run(r, t, 1.2, 16.667f, in);
            return r.update(t, in);
        };
        CHECK(window(1, 33.3f).smooth == Smooth::kSteady);
        CHECK(window(2, 33.3f).smooth == Smooth::kSmallHitches);
        CHECK(window(12, 33.3f).smooth == Smooth::kStuttering);  // 12 of ~180 (6.7%), all within 1.2 s: a burst
        CHECK(window(12, 50.0f).smooth == Smooth::kStuttering);  // the same as hitches (over 41.7 ms at 60)
        const Snapshot big = window(1, 120.0f);
        CHECK(big.smooth == Smooth::kStuttering);
        CHECK(big.big_hitches == 1);
        const Snapshot pause = window(1, 300.0f);
        CHECK(pause.smooth == Smooth::kSteady);
        CHECK(pause.pauses == 1);
        CHECK(near(pause.worst_ms, 300.0f));
    }
    // 7. the hold: a new verdict shows only after 4 readings in a row (2 s)
    {
        Readout r;
        double t = 0;
        Inputs in;
        in.target_fps = 60;
        in.update_ms = 10, in.between_ms = 6, in.logic_ms = 4, in.render_ms = 8, in.gpu_ms = 10;
        CHECK(run(r, t, 3.0, 16.667f, in).verdict == Verdict::kAtTarget);
        in.gpu_ms = 21;
        CHECK(run(r, t, 1.4, 22.2f, in).verdict == Verdict::kAtTarget);  // the window still holds 60 fps frames
        CHECK(run(r, t, 2.6, 22.2f, in).verdict == Verdict::kGpu);
    }
    // 9. Uneven: Windfall at 93 fps of 120 (ZeldaSW2 21 Dec, hh.log: 82 of 286 late, worst 21.0 ms): frames 8.3,
    //    8.3, 16.7 ms over and over; its meaning line names the lower setting. A burst of the same late frames in
    //    half a second, or the rhythm with real hitches in it (over 25 ms at 120): stuttering.
    {
        Inputs in;
        in.target_fps = 120, in.lower_setting_fps = 60;
        auto rhythm = [&](double seconds, float hitch_every_s) {
            Readout r;
            double t = 0, next_hitch = hitch_every_s;
            int i = 0;
            while (t < seconds) {
                float ms = (i++ % 3 == 2) ? 16.667f : 8.333f;
                if (hitch_every_s > 0 && t >= next_hitch) ms = 40.0f, next_hitch += hitch_every_s;
                t += ms / 1000.0;
                r.add_frame(t, ms);
                if (r.due(t)) r.update(t, in);
            }
            return r.update(t, in);
        };
        const Snapshot u = rhythm(4.0, 0);
        CHECK(u.smooth == Smooth::kUneven);
        CHECK(u.hitches == 0);
        CHECK(u.late_slices == 6);
        CHECK(near(u.fps, 90.0f, 1.0f));
        char line[160];
        smooth_meaning_text(u, line, sizeof line);
        CHECK(std::string(line) == "Frames arrive in a short-long rhythm. The 60 setting would look smoother.");
        CHECK(std::string(smooth_text(u.smooth)) == "Uneven");
        CHECK(smooth_colour(u.smooth) == Colour::kAmber);
        CHECK(rhythm(4.0, 0.3f).smooth == Smooth::kStuttering);  // ~10 hitches of ~330: 3%
        // the burst: steady 8.3 ms for 2.5 s, then half a second of 16.7 ms frames
        Readout r;
        double t = 0;
        run(r, t, 2.5, 8.333f, in);
        run(r, t, 0.45, 16.667f, in);
        const Snapshot b = r.update(t, in);
        CHECK(b.late_frames > 15);
        CHECK(b.smooth == Smooth::kStuttering);
        // at the 30 setting there is no lower one
        Inputs in30;
        in30.target_fps = 30, in30.lower_setting_fps = 0;
        Snapshot s30 = u;
        s30.in = in30;
        smooth_meaning_text(s30, line, sizeof line);
        CHECK(std::string(line) == "Frames arrive in a short-long rhythm.");
        s30.smooth = Smooth::kSteady;
        smooth_meaning_text(s30, line, sizeof line);
        CHECK(line[0] == 0);
    }
    // 14. cadences (22 Dec 2026, the owner's test load at Windfall: the pacer switching between 90 and 60 fps). A
    //     pattern of frame times repeated for 4 s (with +-0.2 ms of jitter), read at the end.
    {
        auto cadence = [](std::initializer_list<float> pattern, float target) {
            Inputs in;
            in.target_fps = target, in.lower_setting_fps = 60;
            Readout r;
            double t = 0;
            int i = 0;
            while (t < 4.0) {
                for (float base : pattern) {
                    const float ms = base + ((i++ % 3) - 1) * 0.2f;
                    t += ms / 1000.0;
                    r.add_frame(t, ms);
                    if (r.due(t)) r.update(t, in);
                }
            }
            return r.update(t, in);
        };
        // steady 120, 90 and 60: Steady
        CHECK(cadence({8.333f}, 120).smooth == Smooth::kSteady);
        CHECK(cadence({11.07f}, 120).smooth == Smooth::kSteady);
        CHECK(cadence({16.57f}, 120).smooth == Smooth::kSteady);
        CHECK(cadence({33.3f}, 30).smooth == Smooth::kSteady);
        // mostly 90 with runs of 60 (a 60 fps frame is 1.5 x a 90 one: under the old 1.5 x line by 0.03 ms): late
        const Snapshot up = cadence({11.07f, 11.07f, 11.07f, 11.07f, 11.07f, 11.07f, 16.57f, 16.57f}, 120);
        CHECK(up.smooth == Smooth::kUneven);
        CHECK(up.late_frames > 50 && up.early_frames == 0);
        // mostly 60 with a 90 fps frame in 12 (under a tenth): the 90 fps frames are early against the median
        const Snapshot down = cadence({16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f,
                                       16.57f, 11.07f}, 120);
        CHECK(down.smooth == Smooth::kUneven);
        CHECK(down.early_frames > 15 && down.late_frames == 0);
        // 2 in 8 at 90 (over a tenth): the fast beat is the 90 one, the 60 fps frames late; the 90s early against the median
        const Snapshot down2 = cadence({16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 11.07f, 11.07f}, 120);
        CHECK(down2.smooth == Smooth::kUneven);
        CHECK(down2.late_frames > 100 && down2.early_frames > 30);  // (both: the 60s late, the 90s early)
        char line[400];
        log_line(down, line, sizeof line);
        CHECK(std::string(line).find(" early, 0 hitches, off the beat in 6 of 6 half seconds") != std::string::npos);
        // half and half, alternating or in runs (the median falls between the two: the test load's 99 fast and 101 slow)
        CHECK(cadence({11.07f, 16.57f, 11.07f, 16.57f, 11.07f, 11.07f, 16.57f, 16.57f}, 120).smooth == Smooth::kUneven);
        CHECK(cadence({11.07f, 11.07f, 11.07f, 11.07f, 16.57f, 16.57f, 16.57f, 16.57f, 14.0f}, 120).smooth == Smooth::kUneven);
        // the test load's window at 10.1 s: 39 at 90, 15 in between (13 to 14 ms), 142 at 60: once the quarter point
        // fell on an in-between frame and nothing counted
        CHECK(cadence({16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f,
                       16.57f, 16.57f, 11.07f, 11.07f, 11.07f, 11.07f, 13.4f, 13.4f}, 120).smooth == Smooth::kUneven);
        // a tenth at 90 with as many in between: the 90 ones early (the fast beat lands on the in-between frames)
        CHECK(cadence({16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 16.57f, 13.4f, 11.07f}, 120).smooth ==
              Smooth::kUneven);
        // steady 90 with a frame in between now and then (13.4 ms, 1 in 20): Steady
        CHECK(cadence({11.07f, 11.07f, 11.07f, 11.07f, 11.07f, 11.07f, 11.07f, 11.07f, 11.07f, 11.07f, 11.07f, 11.07f,
                       11.07f, 11.07f, 11.07f, 11.07f, 11.07f, 11.07f, 11.07f, 13.4f}, 120).smooth == Smooth::kSteady);
        // 120 and 90 mixed (8.3 and 11.1 ms, 1.33 x and 2.8 ms apart): not counted, Steady (the owner to decide)
        CHECK(cadence({8.333f, 8.333f, 8.333f, 11.07f, 11.07f, 11.07f}, 120).smooth == Smooth::kSteady);
        CHECK(cadence({11.07f, 11.07f, 11.07f, 8.333f, 8.333f, 8.333f}, 120).smooth == Smooth::kSteady);
    }
    // 10. "What this means" (the owner's wording, 21 Dec), with the 30 setting's fallbacks
    {
        Snapshot s;
        s.in.target_fps = 120, s.in.lower_setting_fps = 60;
        char line[200];
        s.verdict = Verdict::kAtTarget;
        meaning_text(s, line, sizeof line);
        CHECK(std::string(line) == "Keeps up with the 120 fps setting here.");
        s.verdict = Verdict::kGameScene;
        meaning_text(s, line, sizeof line);
        CHECK(std::string(line) == "The game can't prepare each picture fast enough for 120. Try the 60 setting for steadier play.");
        s.verdict = Verdict::kGpu;
        meaning_text(s, line, sizeof line);
        CHECK(std::string(line) == "The graphics chip is full at this resolution. A lower resolution or the 60 setting would help.");
        s.in.target_fps = 30, s.in.lower_setting_fps = 0;
        meaning_text(s, line, sizeof line);
        CHECK(std::string(line) == "The graphics chip is full at this resolution. A lower resolution would help.");
        s.verdict = Verdict::kGameLogic;
        meaning_text(s, line, sizeof line);
        CHECK(std::string(line) == "The game's rules (Link, enemies, collisions) can't keep up with 30. This place is heavy even at 30.");
        s.verdict = Verdict::kPacing;
        meaning_text(s, line, sizeof line);
        CHECK(std::string(line) == "Nothing is overloaded; frames are held back so they reach the screen evenly.");
    }
    // 11. the corner: a box 24 px in from the left and 30 up from the bottom of a 1080-line picture, and the same
    //     at 720 lines (scaled), the right side by its pivot
    {
        const CornerInsets ins = {{24, 24, 24, 24}, {400, 350, 30, 160}};
        Place p = place(kBottomLeft, ins, 1920, 1080);
        CHECK(near(p.x, 24) && near(p.y, 1050) && p.pivot_x == 0 && p.pivot_y == 1);
        p = place(kTopRight, ins, 1280, 720);
        CHECK(near(p.x, 1264) && near(p.y, 233.33f) && p.pivot_x == 1 && p.pivot_y == 0);
        p = place(kBottomRight + 4, ins, 1920, 1080);  // (out of range: the low two bits)
        CHECK(near(p.y, 920) && p.pivot_x == 1);
        CHECK(std::string(corner_name(kBottomLeft)) == "Bottom left");
    }
    // 12. Detailed's lines
    {
        Snapshot s;
        s.fps = 59.6f, s.budget_ms = 8.333f;
        s.in = windfall_120();
        s.in.cpu_mhz = 1100, s.in.gpu_mhz = 561, s.in.mem_mhz = 2133, s.in.battery_pct = 82, s.in.charging = 1;
        char line[200];
        heading_text(s, line, sizeof line);
        CHECK(std::string(line) == "60 fps of 120 target");
        budget_text(s, line, sizeof line);
        CHECK(std::string(line) == "Time per frame (budget 8.3 ms for 120 fps)");
        state_text(s, line, sizeof line);
        CHECK(std::string(line) == "Handheld \xC2\xB7 1080p \xC2\xB7 CPU 1100 / GPU 561 MHz");
        CHECK(std::string(verdict_short_text(Verdict::kRenderSubmit)) == "Limited by: sending to GPU (CPU)");
        CHECK(std::string(verdict_short_text(Verdict::kGpu)) == "Limited by: graphics (GPU)");
        // the battery and the temperatures: a temperature not read is left out, a failed read says n/a
        power_text(s, line, sizeof line);
        CHECK(std::string(line) == "Battery 82%, charging");
        s.in.soc_temp_c = 51.6f, s.in.board_temp_c = kReadFailed;
        power_text(s, line, sizeof line);
        CHECK(std::string(line) == "Battery 82%, charging \xC2\xB7 SoC 52 \xC2\xB0" "C \xC2\xB7 board n/a");
        s.in.battery_pct = kBatteryFailed;
        power_text(s, line, sizeof line);
        CHECK(std::string(line) == "Battery n/a \xC2\xB7 SoC 52 \xC2\xB0" "C \xC2\xB7 board n/a");
        {
            char log[768];
            log_line(s, log, sizeof log);
            CHECK(std::strstr(log, "; battery n/a; SoC 51.6 C") != nullptr);
        }
        s.in.battery_pct = -1, s.in.board_temp_c = 40.2f;
        power_text(s, line, sizeof line);
        CHECK(std::string(line) == "SoC 52 \xC2\xB0" "C \xC2\xB7 board 40 \xC2\xB0" "C");
        {
            char log[768];
            Snapshot q = s;
            log_line(q, log, sizeof log);
            CHECK(std::strstr(log, "; SoC 51.6 C; board 40.2 C") != nullptr);
            q.in.soc_temp_c = kReadFailed, q.in.board_temp_c = kNotRead;
            log_line(q, log, sizeof log);
            CHECK(std::strstr(log, "; SoC n/a") != nullptr && std::strstr(log, "board") == nullptr);
        }
        // the short labels and the graph's heading: the target line at the pacing tier's frame time
        CHECK(std::string(part_label(kRenderSubmit)) == "Sending to GPU");
        CHECK(std::string(part_label(kGameScene)) == "Preparing scene");
        CHECK(std::string(graph_title_text()) == "Frame time");
        s.in.pictures_per_update = 2, s.in.update_hz = 29.97f;
        CHECK(near(graph_target_ms(s), 16.683f));
        graph_scale_text(s, line, sizeof line);
        CHECK(std::string(line) == "2 s  /  16.7 ms target");
        s.in.pictures_per_update = 4;
        graph_scale_text(s, line, sizeof line);
        CHECK(std::string(line) == "2 s  /  8.3 ms target");
        s.in.pictures_per_update = 0;  // the tier unknown: the target's budget
        CHECK(near(graph_target_ms(s), 8.333f));
        flags_text(s, line, sizeof line);
        CHECK(std::string(line) == "On: Shadow and light sync");  // (HD pack off in this example)
        s.in.flags[0].on = 0;
        flags_text(s, line, sizeof line);
        CHECK(line[0] == 0);
        Snapshot e;  // nothing known
        state_text(e, line, sizeof line);
        CHECK(line[0] == 0);
        power_text(e, line, sizeof line);
        CHECK(line[0] == 0);
        CHECK(near(bar_fraction(8.333f, 8.333f), 0.5f));
        CHECK(near(bar_fraction(30, 8.333f), 1.0f));
        CHECK(bar_fraction(-1, 8.333f) == 0);
    }
    // 8. no frames yet, or nothing measured: measuring
    {
        Readout r;
        Inputs in;
        const Snapshot& s = r.update(1.0, in);
        CHECK(s.verdict == Verdict::kUnknown);
        CHECK(s.smooth == Smooth::kUnknown);
        CHECK(std::string(verdict_text(s.verdict)) == "Measuring...");
    }
    // 13. Developer's raw counters: name and value pairs (the shared ones first, then the port's), the histogram on its
    //     own line; what is missing left out
    {
        Snapshot s;
        char line[256];
        RawPair pairs[kMaxRawPairs];
        CHECK(raw_pairs(s, pairs, kMaxRawPairs) == 0);  // nothing measured: no pair
        raw_histogram_text(s, line, sizeof line);
        CHECK(line[0] == 0);
        Raw& r = s.in.raw;
        r.render_cpu_ms = 13.4f, r.render_busy_ms_s = 827;
        r.gpu_own_ms = 9.7f, r.gpu_busy_ms = 16.3f, r.gpu_sample_every = 30, r.gpu_behind_pct = 100;
        const float edges[6] = {12, 22, 30, 37, 45, 58};
        for (int i = 0; i < 6; i++) r.present_edges_ms[i] = edges[i];
        r.present_buckets[1] = 31, r.present_mean_ms = 16.68f, r.present_sd_ms = 0.31f;
        r.overlay_cpu_ms = 0.171f, r.overlay_cpu_worst_ms = 0.254f, r.overlay_gpu_ms = 0.021f;
        port_pair(r, 0, "logic", "%.1f ms", 12.5);  // (WWHD's names)
        port_pair(r, 2, "dynres", "%dp", 1080);
        const char* const want[][2] = {
            {"present", "16.68 ms"}, {"jitter", "0.31 ms"}, {"render cpu", "13.40 ms"}, {"render busy", "827 ms/s"},
            {"gpu own", "9.70 ms"}, {"gpu busy", "16.30 ms"}, {"gpu timed", "1 in 30"}, {"gpu behind", "100 %"},
            {"overlay cpu", "0.171 ms"}, {"overlay max", "0.254 ms"}, {"overlay gpu", "0.021 ms"},
            {"logic", "12.5 ms"}, {"dynres", "1080p"},
        };
        const int n = raw_pairs(s, pairs, kMaxRawPairs);
        CHECK(n == int(sizeof want / sizeof want[0]));
        for (int i = 0; i < n && i < int(sizeof want / sizeof want[0]); i++) {
            if (std::string(pairs[i].name) != want[i][0] || std::string(pairs[i].value) != want[i][1])
                std::fprintf(stderr, "pair %d: \"%s\" \"%s\"\n", i, pairs[i].name, pairs[i].value);
            CHECK(std::string(pairs[i].name) == want[i][0] && std::string(pairs[i].value) == want[i][1]);
        }
        CHECK(raw_pairs(s, pairs, 3) == 3);  // never more than asked for
        raw_histogram_text(s, line, sizeof line);
        CHECK(std::string(line) == "present ms  <12 0 \xC2\xB7 12-22 31 \xC2\xB7 22-30 0 \xC2\xB7 30-37 0 \xC2\xB7 37-45 0 \xC2\xB7 45-58 0 \xC2\xB7 58+ 0");
        // a pair too long is cut, never past its room; out of range: nothing
        std::string longer(300, 'x');
        port_pair(r, 3, longer.c_str(), "%s", longer.c_str());
        CHECK(std::strlen(r.port_pairs[3].name) == size_t(kPairName - 1) && std::strlen(r.port_pairs[3].value) == size_t(kPairValue - 1));
        port_pair(r, kPortPairs, "ignored", "x");
        // a port with only some of them
        Snapshot p;
        p.in.raw.overlay_gpu_ms = 0.03f, p.in.raw.gpu_behind_pct = 12;
        CHECK(raw_pairs(p, pairs, kMaxRawPairs) == 2);
        CHECK(std::string(pairs[0].name) == "gpu behind" && std::string(pairs[1].value) == "0.030 ms");
        Readout rd;
        Inputs in = windfall_120();
        in.raw = r;
        in.soc_temp_c = 48;
        const Snapshot& got = rd.update(1.0, in);
        CHECK(got.in.raw.render_cpu_ms == 13.4f && got.version == 6 && got.size == sizeof(Snapshot));
        CHECK(std::string(got.in.raw.port_pairs[0].name) == "logic" && got.in.soc_temp_c == 48);
        CHECK(got.in.board_temp_c == kNotRead);  // (not read unless the port says so)
    }
    if (g_failed) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failed);
        return 1;
    }
    std::printf("sw2_perf_readout: all checks passed\n");
    return 0;
}

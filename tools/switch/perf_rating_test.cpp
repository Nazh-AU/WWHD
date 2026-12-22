// The performance overlay's smoothness rating against frame times recorded on the console (tools/switch/testdata/
// perf_rating/*.txt: one frame time in ms a line, or a frame's hand-over and GPU finish in ms a line, timed as the
// renderer does with perf_overlay/shown_time.h at a 120 Hz refresh). Built and run by test_perf_rating.py: prints each
// reading (R lines: when, its rating, late, early and window frames) and the totals, for the script to check against
// the recording.
//   perf_rating_test FILE TARGET_FPS PICTURES_PER_UPDATE
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

#include "shown_time.h"
#include "sw2_perf_readout.hpp"

using namespace sw2::perf;

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: perf_rating_test FILE TARGET_FPS PICTURES_PER_UPDATE\n");
        return 2;
    }
    FILE* f = std::fopen(argv[1], "r");
    if (!f) {
        std::fprintf(stderr, "cannot open %s\n", argv[1]);
        return 2;
    }
    Inputs in;
    in.target_fps = float(std::atof(argv[2]));
    in.lower_setting_fps = 60;
    in.pictures_per_update = int8_t(std::atoi(argv[3]));
    in.docked = 0;
    Readout r;
    double now = 100.0;  // (any start)
    std::map<std::string, int> counts;
    int readings = 0;
    char line[128];
    constexpr uint64_t kRefreshNs = 8'333'333;  // the 120 Hz screen (handheld)
    uint64_t lastShown = 0;
    while (std::fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == '\n') continue;
        char* rest = nullptr;
        const double a = std::strtod(line, &rest);
        char* rest2 = nullptr;
        const double b = std::strtod(rest, &rest2);
        float ms;
        if (rest2 != rest) {  // a hand-over and a GPU finish (ms)
            const uint64_t shown = perf_overlay::shown_time_ns(uint64_t(a * 1e6), uint64_t(b * 1e6), kRefreshNs);
            const uint64_t prev = lastShown;
            lastShown = shown;
            if (!prev || shown <= prev) continue;
            ms = float(double(shown - prev) / 1e6);
        } else {
            ms = float(a);
        }
        now += ms / 1000.0;
        r.add_frame(now, ms);
        if (r.due(now)) {
            const Snapshot& s = r.update(now, in);
            // the first window's readings (under kSmoothWindowS of frames) are left out
            if (now - 100.0 >= kSmoothWindowS) {
                counts[smooth_text(s.smooth)]++;
                readings++;
                // each reading: when (ms from the first frame), its rating and its counts
                std::printf("R %.3f %s|%u|%u|%u\n", (now - 100.0) * 1000.0, smooth_text(s.smooth), unsigned(s.late_frames),
                            unsigned(s.early_frames), unsigned(s.window_frames));
            }
        }
    }
    std::fclose(f);
    std::printf("readings %d", readings);
    for (const auto& c : counts) std::printf("; %s %d", c.first.c_str(), c.second);
    std::printf("\n");
    return 0;
}

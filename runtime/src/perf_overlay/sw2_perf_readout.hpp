// SPDX-License-Identifier: MPL-2.0
// Master copy kept in a separate shared library (pinned commit e2d5459d83b4). The performance overlay's brain, the same in every port (first written for WWHD, 21 Dec 2026;
// WWHD keeps a byte-identical copy, checked by its tools/switch/check_perf_readout.py). PC test: tests/perf_readout.
//
// No platform, renderer or game code here. A port's adapter feeds it two things: every picture shown (add_frame)
// and, about twice a second, what its threads and the GPU cost (Inputs). It works out the frame rate, a
// smoothness rating, how each part fits its budget and what holds the game back, and keeps all of it in one
// versioned, plain struct (Snapshot): the adapter draws and logs from it, and a later outside reader could copy it
// as bytes (version and size first, no pointers). The words are here too, so the overlay, the log line and the
// reports use the same ones.
//
// The verdict (the owner's mock-up, 21 Dec 2026):
//   budget per picture = 1000 / target fps; pictures per game update k = target / update rate (at least 1)
//   game thread per picture = (update + (k - 1) x in-between) / k; of it the game logic = logic per update / k
//   1. measured fps >= 97% of the target: "Running at target"
//   2. else the part using the largest share of its budget, if 90% or more: "Limited by: ..." that part (the game
//      thread: game logic or preparing the scene, whichever is larger)
//   3. else "Waiting on frame pacing" (nothing full: frames are held so they reach the screen evenly)
//   A new verdict is shown once it has won kVerdictHold readings in a row (no flicker); a second with a pause
//   (a picture over kPauseMs: a load) does not count either way.
// Smoothness, over the last kSmoothWindowS seconds: normal = the median picture time (pauses left out), the fast
// beat = the picture time a tenth of the way up; a picture off the beat is one over 1.4 x the fast beat and over it
// + 4 ms (late), or under normal / 1.4 and under normal - 4 ms (early); a big hitch is one over 100 ms. Steady: at most 1 in 100 off the beat and no big one; small hitches: at
// most 5 in 100 and no big one; Uneven or Stuttering: more (below).
#pragma once
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace sw2::perf {

constexpr uint32_t kSnapshotVersion = 6;  // 2: Uneven, hitches and late_slices; 3: Developer's raw counters (Raw);
                                          // 4: Raw's port-only counters as the port's own lines;
                                          // 5: the SoC and board temperatures; the port's counters as name and
                                          //    value pairs (two columns) instead of lines
                                          // 6: early_frames (late at 1.4 x the fast beat, was 1.5 x the median)

// the parts of a picture's cost; a port without one leaves it unmeasured (-1)
enum Part : uint8_t { kGameLogic, kGameScene, kRenderSubmit, kGpu, kPartCount };
// Smoothness over the last 3 s (pauses over kPauseMs left out), from the median frame time m and the fast beat f
// (the frame time a tenth of the way up: with two cadences mixed, the faster once a tenth of the frames have it):
//   late: a frame over 1.4 f and over f + 4 ms; early: a frame under m / 1.4 and under m - 4 ms. The frame rate
//   switching between two cadences: with a tenth or more of the frames at 90 fps the 60 fps ones are late, with
//   fewer the 90 fps ones are early. (22 Dec 2026, the owner's test load at Windfall: 1.5 x the median let 60 fps
//   frames of 16.57 ms pass at 90 (1.5 x 11.07), and a half-and-half mix has its median between the two, or on the
//   frames in between.) Off the beat: late or early. Hitch: a frame over 2.5 m and over m + 16.7 ms (more than one
//   display refresh late); big hitch: over 100 ms.
//   Stuttering if any big hitch. Else Steady if at most 1% are off the beat; Small hitches if at most 5%.
//   Over 5%: Uneven when at most 1% are hitches and the frames off the beat come in at least 5 of the 6 half seconds
//   (a steady short-long rhythm, as Windfall's 8 / 17 ms at 93 fps, 21 Dec 2026); else Stuttering.
//   Not counted: 120 and 90 fps cadences mixed (8.3 and 11.1 ms: 1.33 x, 2.8 ms apart).
enum class Smooth : uint8_t { kUnknown, kSteady, kSmallHitches, kStuttering, kUneven };
enum class Verdict : uint8_t { kUnknown, kAtTarget, kGameLogic, kGameScene, kGameThread, kRenderSubmit, kGpu, kPacing };
enum class Load : uint8_t { kUnknown, kFits, kClose, kOver };  // green, amber, red
enum class Colour : uint8_t { kText, kLabel, kGreen, kAmber, kRed };

constexpr float kAtTargetShare = 0.97f;  // of the target fps: running at target
constexpr float kLimitShare = 0.90f;     // of a part's budget: it limits
constexpr float kCloseShare = 0.85f;     // of a part's budget: amber from here, red over 1
constexpr int kVerdictHold = 4;          // readings in a row before a new verdict shows (2 s at 2 a second)
constexpr float kPauseMs = 250.0f;       // a picture longer than this is a pause (a load), not a hitch
constexpr float kBigHitchMs = 100.0f;
constexpr float kSmoothWindowS = 3.0f;
constexpr float kLateFactor = 1.4f, kLateExtraMs = 4.0f;    // late: over 1.4 x the fast beat and over it + 4 ms
                                                             // (early: under the median / 1.4 and under it - 4 ms)
constexpr float kHitchFactor = 2.5f, kHitchExtraMs = 16.7f;  // a hitch: over 2.5 x the median and over it + 16.7 ms
constexpr int kSlices = 6, kUnevenSlices = 5;  // Uneven: late frames in at least 5 of the window's 6 half seconds

// The box's corner (a port's setting, 0..3): bit 0 right, bit 1 bottom
enum Corner : uint8_t { kTopLeft, kTopRight, kBottomLeft, kBottomRight, kCornerCount };
// Each port's distances from the screen's edges per corner, in pixels of a 1920 x 1080 picture, chosen to keep
// the box clear of that game's HUD in that corner
struct CornerInsets {
    float x[kCornerCount];
    float y[kCornerCount];
};
// Where the box goes: the screen point (x, y) its own corner sits at, and that corner as a pivot (0 left / top,
// 1 right / bottom), for a box whose size is known only once drawn
struct Place {
    float x, y, pivot_x, pivot_y;
};
Place place(int corner, const CornerInsets& insets, float screen_w, float screen_h);
const char* corner_name(int corner);  // "Top left" ...

// A named on/off switch the port wants listed ("On: ..."), e.g. "HD pack 2x"
struct Flag {
    char name[32];
    uint8_t on;
};
constexpr int kMaxFlags = 6;

// Developer's raw counters, shown as short name and value pairs in two columns (raw_pairs) and the present intervals'
// histogram on a line of its own (raw_histogram_text). The ones every port can have are fields here; the ones only one
// port has go in port_pairs, named as the port's own reports name them (WWHD: "logic", "in-between", "dynres"), so a
// figure on the screen can be found in its log. Anything left as it is here (negative, 0 edges, an empty name) is
// left out. The present intervals are those since the last reading.
constexpr int kPresentBuckets = 7;
constexpr int kPortPairs = 8, kPairName = 16, kPairValue = 24;
struct RawPair {
    char name[kPairName];    // "logic" (UTF-8; cut to fit)
    char value[kPairValue];  // "12.8 ms"
};
struct Raw {
    float render_cpu_ms = -1;                        // "render CPU ms a frame"
    float render_busy_ms_s = -1;                     // "busy ms/s": the render thread's time not spent waiting, a second
    float gpu_own_ms = -1, gpu_busy_ms = -1;         // "GPU own work": its busy time less its waits; "busy": all of it
    int16_t gpu_sample_every = 0;                    // the GPU is timed 1 in this many frames (0: unknown)
    float gpu_behind_pct = -1;                       // "behind": presents with the GPU still at the frame before, %
    float present_edges_ms[kPresentBuckets - 1] = {};  // the buckets' upper edges (0: no histogram)
    uint32_t present_buckets[kPresentBuckets] = {};
    float present_mean_ms = -1, present_sd_ms = -1;
    float overlay_cpu_ms = -1, overlay_cpu_worst_ms = -1;  // the overlay's own drawing on the CPU: mean, worst of 2 s
    float overlay_gpu_ms = -1;                       // and on the GPU (its draw, sampled)
    RawPair port_pairs[kPortPairs] = {};             // the port's own counters, already worded
};
// the port's pair i (0 .. kPortPairs - 1): its name, and its value printf style; both cut to fit
void port_pair(Raw& r, int i, const char* name, const char* fmt, ...) __attribute__((format(printf, 4, 5)));
// Developer's pairs, in order: the general ones (present, jitter, render, GPU, the overlay's own), then the port's.
// How many were written (at most max); the ones not measured are left out.
constexpr int kMaxRawPairs = 12 + kPortPairs;

constexpr float kNotRead = -1000.0f, kReadFailed = -999.0f;  // a temperature the port does not read / could not read
constexpr int8_t kBatteryFailed = -2;                        // Snapshot battery_pct: the port tried and could not read it

// What the port measured (the adapter fills it about twice a second). -1: not measured.
struct Inputs {
    float target_fps = 30;          // the frame rate setting, capped to the screen
    float lower_setting_fps = 0;    // the next lower frame rate setting, for advice (0: none lower)
    float update_hz = 29.97f;       // the game's own updates a second
    float update_ms = -1;           // game thread CPU of a picture that carries a game update (logic + its scene)
    float between_ms = -1;          // game thread CPU of an in-between picture (its scene only)
    float logic_ms = -1;            // of an update, the game logic alone
    float render_ms = -1;           // render thread CPU per picture (sending work to the graphics chip)
    float gpu_ms = -1;              // the GPU's own work per picture
    float overlay_ms = -1;          // the overlay's own drawing, render thread per picture
    int8_t pictures_per_update = 0; // the pacing tier the planner chose: pictures per game update (0: unknown)
    int8_t docked = -1;             // 1 docked, 0 handheld, -1 unknown
    uint16_t res_height = 0;        // the 3D picture's height (720, 900, 1080; 0 unknown)
    uint16_t cpu_mhz = 0, gpu_mhz = 0, mem_mhz = 0;  // 0: not read
    int8_t battery_pct = -1;        // -1: not read (left out); kBatteryFailed: could not be read ("n/a")
    int8_t charging = -1;           // 1 charging, 0 on battery, -1 not read
    // degrees Celsius: the SoC's sensor and the board's; kNotRead leaves it out, kReadFailed shows "n/a"
    float soc_temp_c = kNotRead, board_temp_c = kNotRead;
    Flag flags[kMaxFlags] = {};
    Raw raw;                        // Developer only (the adapter may leave it empty below that level)
};

// Everything the overlay shows, in one plain struct (version and size first: an outside reader checks them)
struct Snapshot {
    uint32_t version = kSnapshotVersion;
    uint32_t size = sizeof(Snapshot);
    uint64_t sequence = 0;  // one more at each reading
    double time_s = 0;      // when, on the adapter's clock
    Inputs in;              // what it was worked out from
    float fps = 0;          // pictures shown in the last second
    float budget_ms = 0;    // per picture at the target
    float pictures_per_update = 1;  // at the target (k above)
    float part_ms[kPartCount] = {-1, -1, -1, -1};  // per picture
    Load part_load[kPartCount] = {};
    float game_thread_ms = -1;  // logic + scene, per picture
    Load game_thread_load = Load::kUnknown;
    Smooth smooth = Smooth::kUnknown;
    uint16_t window_frames = 0, late_frames = 0, big_hitches = 0, pauses = 0;
    uint16_t hitches = 0;     // frames over 2.5 x the median and over it + 16.7 ms (kHitchFactor)
    uint8_t late_slices = 0;  // of the window's 6 half seconds, those with a frame off the beat (late or early)
    uint16_t early_frames = 0;  // frames under the median / 1.4 and under it - 4 ms (kLateFactor)
    float worst_ms = 0;     // the longest picture in the smoothness window (pauses included)
    float normal_ms = 0;    // the median picture
    Verdict verdict = Verdict::kUnknown;  // shown (held: see kVerdictHold)
    Verdict raw_verdict = Verdict::kUnknown;  // this reading's own
};
static_assert(std::is_trivially_copyable_v<Snapshot>, "Snapshot is copied as bytes");

class Readout {
public:
    // every picture shown: the time since the one before, on the adapter's clock (seconds)
    void add_frame(double now_s, float interval_ms);
    // true when a new reading is due (every half second)
    bool due(double now_s) const { return now_s - last_update_s_ >= 0.5; }
    // works out a new reading from the pictures so far and `in`
    const Snapshot& update(double now_s, const Inputs& in);
    const Snapshot& snapshot() const { return snap_; }
    // forget everything (the overlay was turned off)
    void reset();
    // the frame times of the last `seconds` up to `now`, oldest first (the Detailed graph); how many were written
    int recent(double now_s, double seconds, float* out, int max) const;

private:
    static constexpr int kRing = 1024;  // pictures kept: 3 s at up to 340 fps
    struct Pic {
        double at;
        float ms;
    };
    Pic ring_[kRing] = {};
    float scratch_[kRing] = {};  // the smoothness window's frame times, sorted in place
    int head_ = 0, count_ = 0;
    double last_update_s_ = -1e9;
    Verdict candidate_ = Verdict::kUnknown;
    int candidate_n_ = 0;
    Snapshot snap_;
};

// ---- the words (English; the same in the overlay, the log line and the reports)
const char* smooth_text(Smooth s);          // "Steady", "Small hitches", "Stuttering", "Measuring"
Colour smooth_colour(Smooth s);
const char* verdict_text(Verdict v);        // "Running at target", "Limited by: graphics (GPU)", ...
const char* verdict_reason(Verdict v);      // the part alone: "graphics (GPU)" (the log line's "limited by: ...")
const char* verdict_short_text(Verdict v);  // the box's header, in part_label's words: "Limited by: sending to GPU (CPU)"
Colour verdict_colour(Verdict v);
const char* part_name(Part p);              // "Game logic", "Preparing the scene", ...
const char* part_label(Part p);             // the box's short labels: "Game logic", "Preparing scene", "Sending to GPU",
                                            // "Graphics (GPU)"
Colour load_colour(Load l);
// "60 fps" (whole numbers)
void fps_text(const Snapshot& s, char* out, size_t n);
// Detailed: "What this means", one fixed line per verdict (the owner's wording, 21 Dec 2026), with the frame rate
// setting and the next lower one (at the 30 setting, none: the CPU lines say "This place is heavy even at 30.")
void meaning_text(const Snapshot& s, char* out, size_t n);
// Detailed: a second meaning line for the Uneven rating (empty for the others)
void smooth_meaning_text(const Snapshot& s, char* out, size_t n);
// Detailed: "2 frames per game update (60 fps level)"; empty when the tier is unknown
void tier_text(const Snapshot& s, char* out, size_t n);
// Detailed's other lines (" \xC2\xB7 " is the middle dot between items):
//   heading_text "60 fps of 120 target"; budget_text "Time per frame (budget 8.3 ms for 120 fps)";
//   state_text "Handheld \xC2\xB7 1080p \xC2\xB7 CPU 1100 / GPU 561 MHz" (what is unknown left out; the memory clock is
//   Developer's "ram" pair);
//   power_text "Battery 82%, charging \xC2\xB7 SoC 52 \xC2\xB0C \xC2\xB7 board 41 \xC2\xB0C" (a failed temperature read: "n/a");
//   flags_text "On: Shadow and light sync \xC2\xB7 HD pack 2x" (empty when none is on)
void heading_text(const Snapshot& s, char* out, size_t n);
void budget_text(const Snapshot& s, char* out, size_t n);
void state_text(const Snapshot& s, char* out, size_t n);
void power_text(const Snapshot& s, char* out, size_t n);
void flags_text(const Snapshot& s, char* out, size_t n);
// The frame-time graph's target line: the frame time of the current pacing tier (1000 / (updates a second x pictures
// per update): 16.7 ms at "2 frames per game update" of 29.97), else the target's budget when the tier is unknown
float graph_target_ms(const Snapshot& s);
// The graph's heading, two short lines at its top right: "Frame time" and "2 s / 16.7 ms target"
const char* graph_title_text();
void graph_scale_text(const Snapshot& s, char* out, size_t n);
// Developer: the pairs (above) and the present intervals: "present ms  <12 0 \xC2\xB7 12-22 31 \xC2\xB7 ... 58+ 0" (empty
// without a histogram)
int raw_pairs(const Snapshot& s, RawPair* out, int max);
void raw_histogram_text(const Snapshot& s, char* out, size_t n);
// Detailed's bars: a part's share of the bar's full width, which is kBarSpan budgets (the budget mark at 1 / kBarSpan)
constexpr float kBarSpan = 2.0f;
float bar_fraction(float ms, float budget_ms);
// the log line's text (after the adapter's "[perf] " tag): the readings in the overlay's words
void log_line(const Snapshot& s, char* out, size_t n);

}  // namespace sw2::perf

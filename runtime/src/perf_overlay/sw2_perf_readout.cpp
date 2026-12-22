// SPDX-License-Identifier: MPL-2.0
// Master copy kept in a separate shared library (pinned commit e2d5459d83b4). The performance overlay's brain (sw2_perf_readout.hpp: the rules are listed there).
#include "sw2_perf_readout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace sw2::perf {
namespace {
Load load_of(float ms, float budget) {
    if (ms < 0 || budget <= 0) return Load::kUnknown;
    const float share = ms / budget;
    return share > 1.0f ? Load::kOver : share >= kCloseShare ? Load::kClose : Load::kFits;
}
// appends to out (n bytes) at *at, never past the end
void put(char* out, size_t n, size_t* at, const char* fmt, ...) __attribute__((format(printf, 4, 5)));
void put(char* out, size_t n, size_t* at, const char* fmt, ...) {
    if (*at >= n) return;
    va_list ap;
    va_start(ap, fmt);
    const int w = vsnprintf(out + *at, n - *at, fmt, ap);
    va_end(ap);
    if (w > 0) *at = std::min(n - 1, *at + size_t(w));
}
void put_ms(char* out, size_t n, size_t* at, float ms) {
    if (ms < 0) put(out, n, at, "?");
    else put(out, n, at, "%.1f ms", double(ms));
}
}  // namespace

void Readout::add_frame(double now_s, float interval_ms) {
    if (!(interval_ms > 0)) return;
    ring_[head_] = {now_s, interval_ms};
    head_ = (head_ + 1) % kRing;
    count_ = std::min(count_ + 1, kRing);
}

int Readout::recent(double now_s, double seconds, float* out, int max) const {
    int n = 0;
    for (int i = 0; i < count_ && n < max; i++) {
        const Pic& p = ring_[(head_ - 1 - i + kRing) % kRing];
        if (now_s - p.at > seconds) break;
        n++;
    }
    for (int i = 0; i < n; i++) out[i] = ring_[(head_ - n + i + kRing) % kRing].ms;  // oldest first
    return n;
}

void Readout::reset() {
    head_ = count_ = 0;
    last_update_s_ = -1e9;
    candidate_ = Verdict::kUnknown;
    candidate_n_ = 0;
    snap_ = Snapshot{};
}

const Snapshot& Readout::update(double now_s, const Inputs& in) {
    last_update_s_ = now_s;
    Snapshot s = snap_;
    s.sequence++;
    s.time_s = now_s;
    s.in = in;

    // the frame rate: the frames of the last second, over the time they took
    double sum1 = 0;
    int n1 = 0;
    bool pause1 = false;
    // the smoothness window
    float* const ms = scratch_;
    int nw = 0;
    s.pauses = 0;
    s.worst_ms = 0;
    for (int i = 0; i < count_; i++) {
        const Pic& p = ring_[(head_ - 1 - i + kRing) % kRing];
        const double age = now_s - p.at;
        if (age > kSmoothWindowS) break;
        if (age <= 1.0) {
            sum1 += p.ms;
            n1++;
            pause1 |= p.ms > kPauseMs;
        }
        s.worst_ms = std::max(s.worst_ms, p.ms);
        if (p.ms > kPauseMs) s.pauses++;
        else ms[nw++] = p.ms;
    }
    s.fps = sum1 > 0 ? float(n1 * 1000.0 / sum1) : 0;

    // smoothness
    s.window_frames = uint16_t(nw);
    s.late_frames = s.early_frames = s.big_hitches = s.hitches = 0;
    s.late_slices = 0;
    if (nw >= 10) {
        std::nth_element(ms, ms + nw / 2, ms + nw);
        const float med = ms[nw / 2];
        s.normal_ms = med;
        // the fast beat: the frame time a tenth of the way up. With two cadences mixed it is the faster one once a
        // tenth of the frames have it, so frames at the slower one are late even when they are most of the window or
        // half of it (the median then falls between the two, or on frames in between, 13 to 14 ms at the owner's
        // test load). Fewer than a tenth at the faster cadence: those are early against the median
        std::nth_element(ms, ms + nw / 10, ms + nw / 2);
        const float fast = ms[nw / 10];
        const float late_at = std::max(kLateFactor * fast, fast + kLateExtraMs);
        const float early_at = std::min(med / kLateFactor, med - kLateExtraMs);
        const float hitch_at = std::max(kHitchFactor * med, med + kHitchExtraMs);
        // (again over the ring: nth_element reordered ms, and the slices need each frame's age)
        uint8_t slices = 0;
        for (int i = 0; i < count_; i++) {
            const Pic& p = ring_[(head_ - 1 - i + kRing) % kRing];
            const double age = now_s - p.at;
            if (age > kSmoothWindowS) break;
            if (p.ms > kPauseMs) continue;
            const bool late = p.ms > late_at, early = p.ms < early_at;
            s.late_frames += late;
            s.early_frames += early;
            if (late || early) slices |= uint8_t(1u << std::min(kSlices - 1, int(age * kSlices / kSmoothWindowS)));
            if (p.ms > hitch_at) s.hitches++;
            if (p.ms > kBigHitchMs) s.big_hitches++;
        }
        for (int b = 0; b < kSlices; b++) s.late_slices += (slices >> b) & 1;
        const int off = s.late_frames + s.early_frames;
        if (s.big_hitches) s.smooth = Smooth::kStuttering;
        else if (off * 100 <= nw) s.smooth = Smooth::kSteady;
        else if (off * 100 <= 5 * nw) s.smooth = Smooth::kSmallHitches;
        else if (s.hitches * 100 <= nw && s.late_slices >= kUnevenSlices) s.smooth = Smooth::kUneven;
        else s.smooth = Smooth::kStuttering;
    } else {
        s.normal_ms = 0;
        s.smooth = Smooth::kUnknown;
    }

    // the parts, per frame at the target
    const float target = std::max(1.0f, in.target_fps);
    s.budget_ms = 1000.0f / target;
    const float k = std::max(1.0f, target / std::max(1.0f, in.update_hz));
    s.pictures_per_update = k;
    for (float& v : s.part_ms) v = -1;
    s.game_thread_ms = -1;
    if (in.update_ms >= 0) {
        const float between = in.between_ms >= 0 ? in.between_ms
                              : in.logic_ms >= 0 ? std::max(0.0f, in.update_ms - in.logic_ms)
                                                 : in.update_ms;
        s.game_thread_ms = (in.update_ms + (k - 1) * between) / k;
        if (in.logic_ms >= 0) {
            s.part_ms[kGameLogic] = in.logic_ms / k;
            s.part_ms[kGameScene] = std::max(0.0f, s.game_thread_ms - s.part_ms[kGameLogic]);
        }
    }
    s.part_ms[kRenderSubmit] = in.render_ms;
    s.part_ms[kGpu] = in.gpu_ms;
    for (int p = 0; p < kPartCount; p++) s.part_load[p] = load_of(s.part_ms[p], s.budget_ms);
    s.game_thread_load = load_of(s.game_thread_ms, s.budget_ms);

    // this reading's verdict
    Verdict raw = Verdict::kUnknown;
    if (n1 >= 2 && s.fps >= kAtTargetShare * target) {
        raw = Verdict::kAtTarget;
    } else if (n1 >= 2) {
        float best = -1;
        int which = -1;  // 0 game thread, 1 render thread, 2 GPU
        const float shares[3] = {s.game_thread_ms, s.part_ms[kRenderSubmit], s.part_ms[kGpu]};
        for (int i = 0; i < 3; i++)
            if (shares[i] >= 0 && shares[i] / s.budget_ms > best) best = shares[i] / s.budget_ms, which = i;
        if (which < 0) raw = Verdict::kUnknown;
        else if (best < kLimitShare) raw = Verdict::kPacing;
        else if (which == 1) raw = Verdict::kRenderSubmit;
        else if (which == 2) raw = Verdict::kGpu;
        else if (s.part_ms[kGameLogic] >= 0)
            raw = s.part_ms[kGameLogic] >= s.part_ms[kGameScene] ? Verdict::kGameLogic : Verdict::kGameScene;
        else
            raw = Verdict::kGameThread;
    }
    s.raw_verdict = raw;
    // shown: at once the first time, else once it has won kVerdictHold readings in a row; a second with a pause
    // (a load) does not count
    if (!pause1 && raw != Verdict::kUnknown) {
        if (s.verdict == Verdict::kUnknown) {
            s.verdict = raw;
            candidate_n_ = 0;
        } else if (raw == s.verdict) {
            candidate_n_ = 0;
        } else if (raw == candidate_) {
            if (++candidate_n_ >= kVerdictHold) {
                s.verdict = raw;
                candidate_n_ = 0;
            }
        } else {
            candidate_ = raw;
            candidate_n_ = 1;
        }
    }
    snap_ = s;
    return snap_;
}

const char* smooth_text(Smooth s) {
    switch (s) {
    case Smooth::kSteady: return "Steady";
    case Smooth::kSmallHitches: return "Small hitches";
    case Smooth::kStuttering: return "Stuttering";
    case Smooth::kUneven: return "Uneven";
    default: return "Measuring";
    }
}
Colour smooth_colour(Smooth s) {
    switch (s) {
    case Smooth::kSteady: return Colour::kGreen;
    case Smooth::kSmallHitches: return Colour::kAmber;
    case Smooth::kStuttering: return Colour::kRed;
    case Smooth::kUneven: return Colour::kAmber;
    default: return Colour::kLabel;
    }
}
const char* verdict_reason(Verdict v) {
    switch (v) {
    case Verdict::kAtTarget: return "running at target";
    case Verdict::kGameLogic: return "game logic (game thread, CPU)";
    case Verdict::kGameScene: return "preparing the scene (game thread, CPU)";
    case Verdict::kGameThread: return "the game thread (CPU)";
    case Verdict::kRenderSubmit: return "sending work to the graphics chip (render thread, CPU)";
    case Verdict::kGpu: return "graphics (GPU)";
    case Verdict::kPacing: return "waiting on frame pacing";
    default: return "measuring";
    }
}
const char* verdict_text(Verdict v) {
    switch (v) {
    case Verdict::kAtTarget: return "Running at target";
    case Verdict::kGameLogic: return "Limited by: game logic (game thread, CPU)";
    case Verdict::kGameScene: return "Limited by: preparing the scene (game thread, CPU)";
    case Verdict::kGameThread: return "Limited by: the game thread (CPU)";
    case Verdict::kRenderSubmit: return "Limited by: sending work to the graphics chip (render thread, CPU)";
    case Verdict::kGpu: return "Limited by: graphics (GPU)";
    case Verdict::kPacing: return "Waiting on frame pacing";
    default: return "Measuring...";
    }
}
const char* verdict_short_text(Verdict v) {
    switch (v) {
    case Verdict::kAtTarget: return "Running at target";
    case Verdict::kGameLogic: return "Limited by: game logic (CPU)";
    case Verdict::kGameScene: return "Limited by: preparing scene (CPU)";
    case Verdict::kGameThread: return "Limited by: game thread (CPU)";
    case Verdict::kRenderSubmit: return "Limited by: sending to GPU (CPU)";
    case Verdict::kGpu: return "Limited by: graphics (GPU)";
    case Verdict::kPacing: return "Waiting on frame pacing";
    default: return "Measuring...";
    }
}
Colour verdict_colour(Verdict v) {
    return v == Verdict::kAtTarget ? Colour::kGreen : v == Verdict::kUnknown ? Colour::kLabel : Colour::kAmber;
}
const char* part_name(Part p) {
    switch (p) {
    case kGameLogic: return "Game logic";
    case kGameScene: return "Preparing the scene";
    case kRenderSubmit: return "Sending work to the graphics chip";
    case kGpu: return "Graphics (GPU)";
    default: return "?";
    }
}
const char* part_label(Part p) {
    switch (p) {
    case kGameLogic: return "Game logic";
    case kGameScene: return "Preparing scene";
    case kRenderSubmit: return "Sending to GPU";
    case kGpu: return "Graphics (GPU)";
    default: return "?";
    }
}
Colour load_colour(Load l) {
    switch (l) {
    case Load::kFits: return Colour::kGreen;
    case Load::kClose: return Colour::kAmber;
    case Load::kOver: return Colour::kRed;
    default: return Colour::kLabel;
    }
}
void fps_text(const Snapshot& s, char* out, size_t n) { snprintf(out, n, "%ld fps", std::lround(double(s.fps))); }

void meaning_text(const Snapshot& s, char* out, size_t n) {
    const long t = std::lround(double(s.in.target_fps)), l = std::lround(double(s.in.lower_setting_fps));
    const bool lower = l > 0;
    char cpu_end[64];
    if (lower) snprintf(cpu_end, sizeof cpu_end, "Try the %ld setting for steadier play.", l);
    else snprintf(cpu_end, sizeof cpu_end, "This place is heavy even at 30.");
    switch (s.verdict) {
    case Verdict::kAtTarget: snprintf(out, n, "Keeps up with the %ld fps setting here.", t); break;
    case Verdict::kGameLogic:
        snprintf(out, n, "The game's rules (Link, enemies, collisions) can't keep up with %ld. %s", t, cpu_end);
        break;
    case Verdict::kGameScene: snprintf(out, n, "The game can't prepare each picture fast enough for %ld. %s", t, cpu_end); break;
    case Verdict::kGameThread: snprintf(out, n, "The game's main work can't keep up with %ld. %s", t, cpu_end); break;
    case Verdict::kRenderSubmit:
        snprintf(out, n, "The port can't hand the work to the graphics chip fast enough for %ld. %s", t, cpu_end);
        break;
    case Verdict::kGpu:
        if (lower) snprintf(out, n, "The graphics chip is full at this resolution. A lower resolution or the %ld setting would help.", l);
        else snprintf(out, n, "The graphics chip is full at this resolution. A lower resolution would help.");
        break;
    case Verdict::kPacing: snprintf(out, n, "Nothing is overloaded; frames are held back so they reach the screen evenly."); break;
    default: snprintf(out, n, "Measuring for a few seconds."); break;
    }
}

void smooth_meaning_text(const Snapshot& s, char* out, size_t n) {
    if (!n) return;
    out[0] = 0;
    if (s.smooth != Smooth::kUneven) return;
    const long l = std::lround(double(s.in.lower_setting_fps));
    if (l > 0) snprintf(out, n, "Frames arrive in a short-long rhythm. The %ld setting would look smoother.", l);
    else snprintf(out, n, "Frames arrive in a short-long rhythm.");
}

Place place(int corner, const CornerInsets& insets, float screen_w, float screen_h) {
    const int c = corner & 3;
    const float k = screen_h / 1080.0f;  // the insets are in pixels of a 1080-line picture
    const bool right = c & 1, bottom = c & 2;
    Place p;
    p.x = right ? screen_w - insets.x[c] * k : insets.x[c] * k;
    p.y = bottom ? screen_h - insets.y[c] * k : insets.y[c] * k;
    p.pivot_x = right ? 1.0f : 0.0f;
    p.pivot_y = bottom ? 1.0f : 0.0f;
    return p;
}

const char* corner_name(int corner) {
    static const char* const kNames[kCornerCount] = {"Top left", "Top right", "Bottom left", "Bottom right"};
    return kNames[corner & 3];
}

void heading_text(const Snapshot& s, char* out, size_t n) {
    snprintf(out, n, "%ld fps of %ld target", std::lround(double(s.fps)), std::lround(double(s.in.target_fps)));
}

void budget_text(const Snapshot& s, char* out, size_t n) {
    snprintf(out, n, "Time per frame (budget %.1f ms for %ld fps)", double(s.budget_ms), std::lround(double(s.in.target_fps)));
}

void state_text(const Snapshot& s, char* out, size_t n) {
    if (!n) return;
    out[0] = 0;
    size_t at = 0;
    const char* const dot = " \xC2\xB7 ";
    if (s.in.docked >= 0) put(out, n, &at, "%s", s.in.docked ? "Docked" : "Handheld");
    if (s.in.res_height) put(out, n, &at, "%s%up", at ? dot : "", unsigned(s.in.res_height));
    if (s.in.cpu_mhz) put(out, n, &at, "%sCPU %u / GPU %u MHz", at ? dot : "", unsigned(s.in.cpu_mhz), unsigned(s.in.gpu_mhz));
}

void power_text(const Snapshot& s, char* out, size_t n) {
    if (!n) return;
    out[0] = 0;
    size_t at = 0;
    const char* const dot = " \xC2\xB7 ";
    if (s.in.battery_pct >= 0)
        put(out, n, &at, "Battery %d%%%s", int(s.in.battery_pct),
            s.in.charging == 1 ? ", charging" : s.in.charging == 0 ? ", on battery" : "");
    else if (s.in.battery_pct == kBatteryFailed)
        put(out, n, &at, "Battery n/a");
    const struct {
        const char* name;
        float c;
    } temps[2] = {{"SoC", s.in.soc_temp_c}, {"board", s.in.board_temp_c}};
    for (const auto& t : temps) {
        if (t.c <= kNotRead) continue;
        if (t.c <= kReadFailed) put(out, n, &at, "%s%s n/a", at ? dot : "", t.name);
        else put(out, n, &at, "%s%s %.0f \xC2\xB0" "C", at ? dot : "", t.name, double(t.c));
    }
}

void flags_text(const Snapshot& s, char* out, size_t n) {
    if (!n) return;
    out[0] = 0;
    size_t at = 0;
    for (const Flag& f : s.in.flags) {
        if (!f.on || !f.name[0]) continue;
        put(out, n, &at, "%s%s", at ? " \xC2\xB7 " : "On: ", f.name);
    }
}

void port_pair(Raw& r, int i, const char* name, const char* fmt, ...) {
    if (i < 0 || i >= kPortPairs) return;
    snprintf(r.port_pairs[i].name, kPairName, "%s", name ? name : "");
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r.port_pairs[i].value, kPairValue, fmt, ap);
    va_end(ap);
}

float graph_target_ms(const Snapshot& s) {
    const int k = s.in.pictures_per_update;
    if (k > 0 && s.in.update_hz > 0) return 1000.0f / (s.in.update_hz * float(k));
    return s.budget_ms;
}

const char* graph_title_text() { return "Frame time"; }

void graph_scale_text(const Snapshot& s, char* out, size_t n) {
    snprintf(out, n, "2 s  /  %.1f ms target", double(graph_target_ms(s)));
}

int raw_pairs(const Snapshot& s, RawPair* out, int max) {
    const Raw& r = s.in.raw;
    int n = 0;
    auto add = [&](const char* name, const char* fmt, double v) {
        if (n >= max) return;
        snprintf(out[n].name, kPairName, "%s", name);
        snprintf(out[n].value, kPairValue, fmt, v);
        n++;
    };
    // the log's names, shortened to fit a column ([dk] fps and [dk] pacing lines)
    if (r.present_mean_ms >= 0) add("present", "%.2f ms", double(r.present_mean_ms));
    if (r.present_sd_ms >= 0) add("jitter", "%.2f ms", double(r.present_sd_ms));
    if (r.render_cpu_ms >= 0) add("render cpu", "%.2f ms", double(r.render_cpu_ms));
    if (r.render_busy_ms_s >= 0) add("render busy", "%.0f ms/s", double(r.render_busy_ms_s));
    if (r.gpu_own_ms >= 0) add("gpu own", "%.2f ms", double(r.gpu_own_ms));
    if (r.gpu_busy_ms >= 0) add("gpu busy", "%.2f ms", double(r.gpu_busy_ms));
    if (r.gpu_sample_every > 0) add("gpu timed", "1 in %.0f", double(r.gpu_sample_every));
    if (r.gpu_behind_pct >= 0) add("gpu behind", "%.0f %%", double(r.gpu_behind_pct));
    if (r.overlay_cpu_ms >= 0) add("overlay cpu", "%.3f ms", double(r.overlay_cpu_ms));
    if (r.overlay_cpu_worst_ms >= 0) add("overlay max", "%.3f ms", double(r.overlay_cpu_worst_ms));
    if (r.overlay_gpu_ms >= 0) add("overlay gpu", "%.3f ms", double(r.overlay_gpu_ms));
    if (s.in.mem_mhz) add("ram", "%.0f MHz", double(s.in.mem_mhz));
    for (const RawPair& p : r.port_pairs) {
        if (n >= max) break;
        if (!p.name[0]) continue;
        out[n++] = p;
        out[n - 1].name[kPairName - 1] = out[n - 1].value[kPairValue - 1] = 0;
    }
    return n;
}

void raw_histogram_text(const Snapshot& s, char* out, size_t n) {
    if (!n) return;
    out[0] = 0;
    size_t at = 0;
    const Raw& r = s.in.raw;
    if (r.present_edges_ms[0] <= 0) return;
    uint32_t total = 0;
    for (uint32_t b : r.present_buckets) total += b;
    if (!total) return;
    put(out, n, &at, "present ms ");
    for (int i = 0; i < kPresentBuckets; i++) {
        const char* const sep = i ? " \xC2\xB7 " : " ";
        if (i == 0) put(out, n, &at, "%s<%.0f %u", sep, double(r.present_edges_ms[0]), unsigned(r.present_buckets[0]));
        else if (i == kPresentBuckets - 1)
            put(out, n, &at, "%s%.0f+ %u", sep, double(r.present_edges_ms[i - 1]), unsigned(r.present_buckets[i]));
        else
            put(out, n, &at, "%s%.0f-%.0f %u", sep, double(r.present_edges_ms[i - 1]), double(r.present_edges_ms[i]),
                unsigned(r.present_buckets[i]));
    }
}

float bar_fraction(float ms, float budget_ms) {
    if (ms <= 0 || budget_ms <= 0) return 0;
    return std::min(1.0f, ms / (kBarSpan * budget_ms));
}

void tier_text(const Snapshot& s, char* out, size_t n) {
    const int k = s.in.pictures_per_update;
    if (k <= 0) {
        if (n) out[0] = 0;
        return;
    }
    snprintf(out, n, "%d frame%s per game update (%d fps level)", k, k == 1 ? "" : "s", 30 * k);
}

void log_line(const Snapshot& s, char* out, size_t n) {
    if (!n) return;
    out[0] = 0;
    size_t at = 0;
    const Inputs& in = s.in;
    put(out, n, &at, "%ld fps of %ld target; ", std::lround(double(s.fps)), std::lround(double(in.target_fps)));
    if (s.smooth == Smooth::kUnknown) put(out, n, &at, "smoothness: measuring");
    else {
        char word[24];
        snprintf(word, sizeof word, "%s", smooth_text(s.smooth));
        if (word[0] >= 'A' && word[0] <= 'Z') word[0] = char(word[0] - 'A' + 'a');  // mid-sentence
        put(out, n, &at, "%s (%u of %u frames late, worst %.1f ms", word, unsigned(s.late_frames),
            unsigned(s.window_frames), double(s.worst_ms));
        if (s.early_frames) put(out, n, &at, ", %u early", unsigned(s.early_frames));
        if (s.late_frames || s.early_frames)
            put(out, n, &at, ", %u hitches, %s in %u of %d half seconds", unsigned(s.hitches),
                s.early_frames ? "off the beat" : "late", unsigned(s.late_slices), kSlices);
        if (s.big_hitches) put(out, n, &at, ", %u over 100 ms", unsigned(s.big_hitches));
        if (s.pauses) put(out, n, &at, ", %u loading pauses", unsigned(s.pauses));
        put(out, n, &at, ")");
    }
    // the verdict, in the overlay's words
    if (s.verdict == Verdict::kAtTarget || s.verdict == Verdict::kPacing || s.verdict == Verdict::kUnknown)
        put(out, n, &at, "; %s", verdict_reason(s.verdict));
    else
        put(out, n, &at, "; limited by: %s", verdict_reason(s.verdict));
    if (s.raw_verdict != s.verdict && s.raw_verdict != Verdict::kUnknown)
        put(out, n, &at, " (now %s)", verdict_reason(s.raw_verdict));
    put(out, n, &at, "; per frame: ");
    if (s.part_ms[kGameLogic] >= 0) {
        put(out, n, &at, "game logic %.1f + preparing the scene %.1f = game thread ", double(s.part_ms[kGameLogic]),
            double(s.part_ms[kGameScene]));
        put_ms(out, n, &at, s.game_thread_ms);
    } else {
        put(out, n, &at, "game thread ");
        put_ms(out, n, &at, s.game_thread_ms);
    }
    put(out, n, &at, ", sending work to the graphics chip ");
    put_ms(out, n, &at, s.part_ms[kRenderSubmit]);
    put(out, n, &at, ", graphics (GPU) ");
    put_ms(out, n, &at, s.part_ms[kGpu]);
    put(out, n, &at, "; budget %.1f ms", double(s.budget_ms));
    if (in.pictures_per_update > 0)
        put(out, n, &at, "; %d frame%s per game update", int(in.pictures_per_update), in.pictures_per_update == 1 ? "" : "s");
    if (in.docked >= 0) put(out, n, &at, "; %s", in.docked ? "docked" : "handheld");
    if (in.res_height) put(out, n, &at, "; %up", unsigned(in.res_height));
    if (in.cpu_mhz)
        put(out, n, &at, "; CPU %u / GPU %u / memory %u MHz", unsigned(in.cpu_mhz), unsigned(in.gpu_mhz), unsigned(in.mem_mhz));
    if (in.battery_pct >= 0)
        put(out, n, &at, "; battery %d%%%s", int(in.battery_pct), in.charging == 1 ? ", charging" : in.charging == 0 ? ", on battery" : "");
    else if (in.battery_pct == kBatteryFailed)
        put(out, n, &at, "; battery n/a");
    // the temperatures in degrees C, "n/a" for a failed read
    const struct {
        const char* name;
        float c;
    } temps[2] = {{"SoC", in.soc_temp_c}, {"board", in.board_temp_c}};
    for (const auto& t : temps) {
        if (t.c <= kNotRead) continue;
        if (t.c <= kReadFailed) put(out, n, &at, "; %s n/a", t.name);
        else put(out, n, &at, "; %s %.1f C", t.name, double(t.c));
    }
    bool first = true;
    for (const Flag& f : in.flags)
        if (f.on && f.name[0]) {
            put(out, n, &at, "%s%s", first ? "; on: " : ", ", f.name);
            first = false;
        }
    if (in.overlay_ms >= 0) put(out, n, &at, "; overlay %.2f ms", double(in.overlay_ms));
}

}  // namespace sw2::perf

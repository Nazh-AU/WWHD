// perf_overlay_switch.h: WWHD's adapter for the performance overlay's brain and box (perf_overlay/sw2_perf_readout.hpp and
// sw2_perf_box.hpp, byte-identical copies of the shared library's: tools/switch/check_perf_readout.py)
#include "../pacing_trace.h"  // (local) the debug command "pacelog"
#include "perf_overlay_switch.h"

#include <switch.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "settings_switch.h"
#include "../gfx/switch_renderer.h"
#include "../interp.h"
#include "../overlay/extensions.h"
#include "../overlay/hostui.h"
#include "../overlay/overlay.h"
#include "cores_switch.h"
#include "debug_server.h"
#include "../perf_overlay/sw2_perf_box.hpp"
#include "../perf_overlay/sw2_perf_readout.hpp"
#include "../runtime.h"
#include "thread_sampler.h"

namespace overlay_switch { bool dev_options(); }  // "Show developer options" (overlay_switch.cpp)

namespace perf_overlay {
namespace {
using namespace sw2::perf;

std::atomic<int> g_level{0};     // as saved (may be above what this build offers: max_level clamps it)
std::atomic<bool> g_log{false};  // switchPerfLog
std::atomic<int> g_corner{kBottomLeft};  // switchPerfCorner
std::atomic<int> g_style{0};      // switchPerfStyle: 0 Open, 1 Panel
std::atomic<int> g_ink{0};        // switchPerfInk: 0 white, 1 warm yellow
std::atomic<uint64_t> g_changedAt{0};  // when the combo changed the level (system ticks): its notice
std::atomic<int> g_changedTo{-1};

// the render thread's own (on_present, draw_picture, note_overlay_ns)
Readout g_readout;
bool g_active = false;
uint64_t g_lastTick = 0;
double g_lastLog = -1;
double g_lastGraph = -1;     // when the graph was last sent to be painted
double g_overlayAvgMs = -1;  // the box's drawing per frame, averaged
double g_overlayWorstMs = -1;  // and its worst frame in the last full 2 s (Developer)
uint32_t g_uploads = 0;      // frames that uploaded a new picture (for the 10 s line)
int g_windowH = 0;           // the window's height in pixels, as the renderer last gave it (draw_picture)
bool g_plOpen = false, g_tsOpen = false;  // (the overlay's thread's) services it opened, closed by stop_reader
// (the overlay's thread's) the two temperature sessions (SoC, board), opened at the first read and kept open: opening
// and closing both every second took 3.3 to 4.2 ms a read, worst 8.3 (22 Dec, b36c464 on ZeldaSW2); closed by
// stop_reader before tsExit
TsSession g_tsSession[2];
bool g_tsSessionOpen[2] = {false, false};
// Detailed's console state, read on the overlay's thread and taken by gather() on the render thread
std::atomic<uint32_t> g_cpuMhz{0}, g_gpuMhz{0}, g_memMhz{0};
std::atomic<int> g_batteryPct{-1}, g_charging{-1};
std::atomic<float> g_socTemp{kNotRead}, g_boardTemp{kNotRead};
std::atomic<bool> g_readInline{false};  // (test, "perf reader host"): the reads on the host loop, as before 21 Dec
std::mutex g_lineMu;
std::string g_lastLine;  // the last [perf] line (the debug server's "perf")

// Each corner's distances from the screen's edges, in pixels of the 1920 x 1080 picture, clear of WWHD's HUD there
// (measured 21 Dec 2026 on ZeldaSW2's screenshots, records/perf_overlay/c0_dai.png: Earth Temple, 13 hearts, magic,
// the d-pad with the Wind Waker):
//   top left: the hearts (two rows from 11 hearts), the magic meter and the d-pad with its items (the down item ends
//     about 333 px down): below them, 400 down;
//   top right: the Y / X / R / B buttons and their items end about 330 px down: 350;
//   bottom left: nothing of the game's in play;
//   bottom right: the keys and rupees start about 940 px down: 160 up; the GamePad picture when it is on (a third of
//     the width, 360 px high and 27 from the edges, backend.cpp draw_picture): 410 up.
constexpr CornerInsets kInsets = {{24, 24, 24, 24}, {400, 350, 24, 160}};
constexpr float kInsetBottomRightPip = 410;
// bottom left while the boat compass and clock are drawn (Simple and Detailed; Developer stays): above them (their top about 147 px up, measured on 22 Dec's
// sea screenshots, final_look/sea_*.png and v060/use_r/round2/crane1.png; a gap of 18). One fixed height, so the box
// moves once each way even while the compass slides or fades in; the measured top is logged for each appearance
constexpr float kInsetBottomLeftCompass = 165;
constexpr double kCompassHold = 1.0;  // (s) the box comes back down this long after the compass was last drawn
constexpr double kGraphEvery = 0.1;  // (s) the graph painted again this often at Detailed and above

double seconds(uint64_t ticks) { return double(ticks) / double(armGetSystemTickFreq()); }

const char* level_name(int l) {
    switch (l) {
    case kSimple: return "Simple";
    case kDetailed: return "Detailed";
    case kDeveloper: return "Developer";
    default: return "Off";
    }
}
const char* style_name(int s) { return s == 1 ? "Panel" : "Open"; }
const char* ink_name(int i) { return i == 1 ? "warm yellow" : "white"; }

void name_flag(Flag& f, const char* name, bool on) {
    snprintf(f.name, sizeof f.name, "%s", name);
    f.on = on ? 1 : 0;
}

// the readings, from what the game already measures (all atomics; see each getter)
Inputs gather() {
    Inputs in;
    const int mode = interp::mode();  // 0: 30 fps, 1 frame interpolation at fps(), 2 true 60
    const int setting = mode == 0 ? 30 : mode == 2 ? 60 : interp::fps();
    in.target_fps = float(mode == 0 ? 30 : mode == 2 ? 60 : std::max(30, interp::output_fps()));
    in.lower_setting_fps = setting >= 120 ? 60.f : setting > 30 ? 30.f : 0.f;
    in.update_hz = 29.97f;
    const float update = interp::dynres_logic_ms(), between = interp::dynres_hold_ms(), logic = interp::logic_cpu_ms();
    in.update_ms = update > 0 ? update : -1;
    in.between_ms = mode != 0 && between > 0 ? between : -1;
    in.logic_ms = logic > 0 ? logic : -1;
    const float render = gfxsw::render_cpu_ms(), gpu = gfxsw::gpu_own_ms();
    in.render_ms = render > 0 ? render : -1;
    in.gpu_ms = gpu > 0 ? gpu : -1;
    in.overlay_ms = float(g_overlayAvgMs);
    // the pacing tier: the frames the planner draws per game update (paced interpolation), else 1 at 30 fps
    if (interp::dynres_in_between_cap() > 0) in.pictures_per_update = int8_t(interp::dynres_planned() + 1);
    else if (mode == 0) in.pictures_per_update = 1;
    in.docked = switch_settings::active_mode() == switch_settings::kDocked ? 1 : 0;
    in.res_height = uint16_t(720.0f * gfxsw::dynamic_res_scale() + 0.5f);
    if (level() >= kDetailed) {
        in.cpu_mhz = uint16_t(g_cpuMhz.load(std::memory_order_relaxed));
        in.gpu_mhz = uint16_t(g_gpuMhz.load(std::memory_order_relaxed));
        in.mem_mhz = uint16_t(g_memMhz.load(std::memory_order_relaxed));
        in.battery_pct = int8_t(g_batteryPct.load(std::memory_order_relaxed));
        in.charging = int8_t(g_charging.load(std::memory_order_relaxed));
        in.soc_temp_c = g_socTemp.load(std::memory_order_relaxed);
        in.board_temp_c = g_boardTemp.load(std::memory_order_relaxed);
    }
    if (level() >= kDeveloper) {
        // the raw counters, as the 5 s log lines name them ([dk] dynamic resolution, [dk] fps, [dk] pacing)
        Raw& r = in.raw;
        gfxsw::DevCounters d;
        gfxsw::dev_counters(d);
        r.render_cpu_ms = d.render_cpu_ms > 0 ? d.render_cpu_ms : -1;
        r.render_busy_ms_s = d.render_busy_ms_s;
        r.gpu_own_ms = d.gpu_own_ms >= 0 ? d.gpu_own_ms : -1;
        r.gpu_busy_ms = d.gpu_busy_ms >= 0 ? d.gpu_busy_ms : -1;
        r.gpu_sample_every = int16_t(d.gpu_sample_every);
        r.gpu_behind_pct = d.gpu_behind_pct;
        for (int i = 0; i < kPresentBuckets - 1; i++) r.present_edges_ms[i] = d.present_edges_ms[i];
        for (int i = 0; i < kPresentBuckets; i++) r.present_buckets[i] = d.present_buckets[i];
        r.present_mean_ms = d.present_mean_ms, r.present_sd_ms = d.present_sd_ms;
        r.overlay_cpu_ms = float(g_overlayAvgMs);
        r.overlay_cpu_worst_ms = float(g_overlayWorstMs);
        r.overlay_gpu_ms = d.overlay_gpu_ms >= 0 ? d.overlay_gpu_ms : -1;
        // WWHD's own counters, named as its 5 s lines name them ([dk] dynamic resolution, [dk] fps)
        int i = 0;
        if (update > 0) port_pair(r, i++, "logic", "%.1f ms", double(update));
        if (between > 0) port_pair(r, i++, "in-between", "%.1f ms", double(between));
        if (logic > 0) port_pair(r, i++, "execute", "%.1f ms", double(logic));
        if (d.step_threads >= 0) {
            port_pair(r, i++, "step t/g/p", "%d/%d/%d", d.step_threads, d.step_gpu, d.step_planner);
            port_pair(r, i++, "step fits", "%d", d.step_fits);
        }
        port_pair(r, i++, "draws", "%.0f", double(std::max(0.f, d.draws_per_frame)));
        port_pair(r, i++, "shaders wait", "%d", d.shaders_waiting);
        if (d.res_top_lines) port_pair(r, i++, "dynres", "%dp (top %dp)", d.res_lines, d.res_top_lines);
        else port_pair(r, i++, "dynres", "%dp", d.res_lines);
    }
    name_flag(in.flags[0], "Shadow and light sync", shadow_debug::rsync(-1) != 0);
    const int hd = gfxsw::hd2d();
    name_flag(in.flags[1], hd >= 4 ? "HD pack 4x" : "HD pack 2x", hd > 0);
    name_flag(in.flags[2], "120 fps setting", mode == 1 && setting == 120);
    return in;
}

// ---- the box: painted on the overlay's own thread (Box, sw2_perf_box.hpp), drawn by the renderer as one picture.
// Dear ImGui laid it out on the render thread before (22 Dec: Simple 0.12 to 0.14 ms a frame, Detailed and Developer
// about 0.17); now the render thread only copies a new picture to the GPU when one is painted and draws one quad.

// what the render thread sends to be painted (a reading, and the graph's frame times), under g_reqMu
constexpr int kGraphMax = 512;
struct Request {
    Snapshot s;
    float graph[kGraphMax];
    int n = 0, level = 0, window_h = 0, style = 0, ink = 0;
    uint64_t graph_version = 0;
    bool pending = false;
};
std::mutex g_reqMu;
std::condition_variable g_reqCv;
Request g_req;

// the latest painted picture (the painter swaps a new one in; draw_picture reads it), under g_picMu
struct Painted {
    std::vector<uint32_t> px;
    int w = 0, h = 0, box_w = 0, box_h = 0, bleed = 0, level = 0;
    uint64_t version = 0;
};
std::mutex g_picMu;
Painted g_front;
// the painter's own figures, for the 10 s line (render thread reads them)
std::atomic<uint32_t> g_paints{0};
std::atomic<uint64_t> g_paintNs{0}, g_paintWorstNs{0};

// render thread: a reading (or the graph's frame times) to be painted
void request_paint(const Snapshot& s, double now, int lvl, int window_h) {
    static uint64_t graphVersion = 0;
    std::lock_guard lk(g_reqMu);
    Request& r = g_req;
    r.s = s;
    r.n = lvl >= kDetailed ? g_readout.recent(now, 2.0, r.graph, kGraphMax) : 0;
    r.level = lvl, r.window_h = window_h;
    r.style = g_style.load(std::memory_order_relaxed);
    r.ink = g_ink.load(std::memory_order_relaxed);
    r.graph_version = lvl >= kDetailed ? ++graphVersion : 0;
    r.pending = true;
    g_reqCv.notify_one();
}

// the overlay's thread: paints a waiting request, if any (the Box and its font are this thread's own)
void paint_pending() {
    static Box box;
    static bool fontTried = false, fontOk = false;
    static Request req;
    static int lookStyle = -1, lookInk = -1;
    static Painted back;
    {
        std::lock_guard lk(g_reqMu);
        if (!g_req.pending) return;
        req = g_req;
        g_req.pending = false;
    }
    if (!fontTried) {
        // the console's own font (the shared font service, as the settings overlay's); plExit in stop_reader
        fontTried = true;
        PlFontData font;
        if (R_SUCCEEDED(plInitialize(PlServiceType_User))) {
            g_plOpen = true;
            if (R_SUCCEEDED(plGetSharedFontByType(&font, PlSharedFontType_Standard)))
                fontOk = box.setup(static_cast<const uint8_t*>(font.address), font.size);
        }
        LOG("[perf] box font: %s", fontOk ? "the system's shared font" : "NOT AVAILABLE (no box)");
    }
    if (!fontOk) return;
    if (req.style != lookStyle || req.ink != lookInk) {
        BoxLook look;
        look.style = req.style == 1 ? BoxStyle::kPanel : BoxStyle::kOpen;
        look.text = req.ink == 1 ? kInkWarmYellow : kInkWhite;
        box.set_look(look);
        lookStyle = req.style, lookInk = req.ink;
    }
    int w = 0, h = 0;
    const uint64_t v0 = box.version();
    const uint32_t* px = box.picture(req.s, req.graph, req.n, req.level, req.window_h, &w, &h, req.graph_version);
    if (!px || box.version() == v0) return;
    const uint64_t ns = box.last_paint_ns();
    g_paints.fetch_add(1, std::memory_order_relaxed);
    g_paintNs.fetch_add(ns, std::memory_order_relaxed);
    if (ns > g_paintWorstNs.load(std::memory_order_relaxed)) g_paintWorstNs.store(ns, std::memory_order_relaxed);
    back.px.assign(px, px + size_t(w) * size_t(h));
    back.w = w, back.h = h, back.bleed = box.bleed();
    back.box_w = w - 2 * back.bleed, back.box_h = h - 2 * back.bleed;
    back.level = req.level;
    {
        std::lock_guard lk(g_picMu);
        back.version = g_front.version + 1;
        std::swap(back, g_front);
    }
    // the box's size in the log when it changes (the HUD clearances are checked from these)
    static int lastW = 0, lastH = 0, lastLevel = -1, lastStyle = -1;
    if (std::abs(w - lastW) >= 4 || std::abs(h - lastH) >= 4 || req.level != lastLevel || req.style != lastStyle) {
        LOG("[perf] box (%s, %s, %s): %d x %d px with %d px around it for Open's shadow (window %d lines), "
            "painted in %.3f ms", level_name(req.level), style_name(req.style), ink_name(req.ink), w - 2 * box.bleed(),
            h - 2 * box.bleed(), box.bleed(), req.window_h, double(ns) / 1e6);
        lastW = w, lastH = h, lastLevel = req.level, lastStyle = req.style;
    }
}
}  // namespace

int max_level() { return std::min(kBuiltLevel, overlay_switch::dev_options() ? kDeveloper : kDetailed); }
int level() {
    const int l = g_level.load(std::memory_order_relaxed);
    // Developer stays when it was chosen (or carried over) even with developer options hidden, as the old counter's
    // "and load" did; never above what this build offers
    return std::clamp(l, 0, std::min(kBuiltLevel, std::max(max_level(), l == kDeveloper ? kDeveloper : 0)));
}
void set_level(int l) {
    l = std::clamp(l, 0, kDeveloper);
    g_level.store(l, std::memory_order_relaxed);
    hostui::post([l] { hostui::set(switch_settings::kKeyPerfOverlay, std::to_string(l)); });
    LOG("[perf] overlay: %s (saved)", level_name(l));
}
void cycle() {
    const int next = level() >= max_level() ? kOff : level() + 1;
    set_level(next);
    g_changedTo.store(next, std::memory_order_relaxed);
    g_changedAt.store(armGetSystemTick(), std::memory_order_relaxed);
}
int corner() { return g_corner.load(std::memory_order_relaxed) & 3; }
void set_corner(int c) {
    c &= 3;
    g_corner.store(c, std::memory_order_relaxed);
    hostui::post([c] { hostui::set(switch_settings::kKeyPerfCorner, std::to_string(c)); });
    LOG("[perf] overlay corner: %s (saved)", corner_name(c));
}
bool log_on() { return g_log.load(std::memory_order_relaxed); }
void set_log(bool on) {
    g_log.store(on, std::memory_order_relaxed);
    hostui::post([on] { hostui::set(switch_settings::kKeyPerfLog, on ? "1" : "0"); });
    LOG("[perf] log line once a second with the overlay off: %s (saved)", on ? "on" : "off");
}
int style() { return g_style.load(std::memory_order_relaxed) == 1 ? 1 : 0; }
void set_style(int s) {
    s = s == 1 ? 1 : 0;
    g_style.store(s, std::memory_order_relaxed);
    hostui::post([s] { hostui::set(switch_settings::kKeyPerfStyle, std::to_string(s)); });
    LOG("[perf] overlay style: %s (saved)", style_name(s));
}
int ink() { return g_ink.load(std::memory_order_relaxed) == 1 ? 1 : 0; }
void set_ink(int i) {
    i = i == 1 ? 1 : 0;
    g_ink.store(i, std::memory_order_relaxed);
    hostui::post([i] { hostui::set(switch_settings::kKeyPerfInk, std::to_string(i)); });
    LOG("[perf] overlay text colour: %s (saved)", ink_name(i));
}

void apply_saved() {
    std::string v;
    if (hostui::get(switch_settings::kKeyPerfOverlay, v) && !v.empty()) {
        g_level.store(std::clamp(atoi(v.c_str()), 0, kDeveloper), std::memory_order_relaxed);
    } else if (hostui::get(switch_settings::kKeyFpsCounter, v) && !v.empty() && atoi(v.c_str()) > 0) {
        // the old "Frame rate counter": Frame rate -> Simple, Frame rate and load -> Developer (the owner, 21 Dec)
        const int old = atoi(v.c_str()), l = old >= 2 ? kDeveloper : kSimple;
        g_level.store(l, std::memory_order_relaxed);
        hostui::set(switch_settings::kKeyPerfOverlay, std::to_string(l));
        LOG("[perf] the old frame rate counter's setting %d carried over: performance overlay %s", old, level_name(l));
    }
    if (hostui::get(switch_settings::kKeyPerfLog, v)) g_log.store(v == "1", std::memory_order_relaxed);
    if (hostui::get(switch_settings::kKeyPerfCorner, v) && !v.empty()) g_corner.store(atoi(v.c_str()) & 3, std::memory_order_relaxed);
    if (hostui::get(switch_settings::kKeyPerfStyle, v) && !v.empty()) g_style.store(atoi(v.c_str()) == 1 ? 1 : 0, std::memory_order_relaxed);
    if (hostui::get(switch_settings::kKeyPerfInk, v) && !v.empty()) g_ink.store(atoi(v.c_str()) == 1 ? 1 : 0, std::memory_order_relaxed);
    if (g_level.load() || g_log.load())
        LOG("[perf] overlay %s (this build offers up to %s; %s, %s text), log line %s", level_name(g_level.load()),
            level_name(kBuiltLevel), style_name(g_style.load()), ink_name(g_ink.load()), g_log.load() ? "on" : "off");
}

std::string cores_report();  // (below, with the overlay's thread)

void register_layer() {
    // tests: "perf", "perf level N", "perf corner N", "perf style N", "perf ink N", "perf log 0|1", "perf cores" (the
    // connection's thread; the setters are any-thread)
    // (local, 22 Dec 2026) "pacelog 0|1": the pacing log (pacing_trace.h; the Dev tab's "Pacing log (every frame)")
    debugsrv::add_command("pacelog", "pacelog [0|1]   the pacing log: a line per game pass, step, flip and present", [](const debugsrv::Args& a) {
        if (a.size() == 1) {
            pacing_trace::set(a[0] == "1");
            LOG("[pace] the pacing log %s (debug server)", pacing_trace::on() ? "on: a line per pass, step, flip and present" : "off");
        }
        return debugsrv::ok(std::string("pacing log ") + (pacing_trace::on() ? "on" : "off"));
    });
    debugsrv::add_command("perf", "perf [level N|corner N|style N|ink N|log 0|1|cores|reader host|thread]   the performance overlay: its settings and last reading", [](const debugsrv::Args& a) {
        if (a.size() == 1 && a[0] == "cores") return debugsrv::ok(cores_report());
        if (a.size() == 2 && a[0] == "level") set_level(atoi(a[1].c_str()));
        else if (a.size() == 2 && a[0] == "corner") set_corner(atoi(a[1].c_str()));
        else if (a.size() == 2 && a[0] == "style") set_style(atoi(a[1].c_str()));
        else if (a.size() == 2 && a[0] == "log") set_log(atoi(a[1].c_str()) != 0);
        else if (a.size() == 2 && a[0] == "ink") set_ink(atoi(a[1].c_str()));
        else if (a.size() == 2 && a[0] == "reader" && (a[1] == "host" || a[1] == "thread")) {
            g_readInline.store(a[1] == "host");  // (test: the reads on the host loop as before, or on their thread)
            LOG("[perf] clocks and battery now read on %s", a[1] == "host" ? "the host loop (test)" : "the overlay's own thread");
        }
        else if (!a.empty()) return debugsrv::err("usage: perf [level N|corner N|style N|ink N|log 0|1|cores|reader host|reader thread]");
        std::string line;
        {
            std::lock_guard lk(g_lineMu);
            line = g_lastLine;
        }
        return debugsrv::ok(std::string("level ") + level_name(level()) + ", corner " + corner_name(corner()) + ", " +
                            style_name(style()) + ", " + ink_name(ink()) + (log_on() ? ", log line on" : "") +
                            " text\n" + (line.empty() ? "(no reading yet)" : line));
    });
    // the combo's notice, for 1.5 s (the settings overlay's bottom line; Dear ImGui runs only while it shows). The box
    // itself is drawn by the renderer (draw_picture), not in this layer
    overlay::ext::add_frame_layer({[](std::string& toast) {
                                       const uint64_t at = g_changedAt.load(std::memory_order_relaxed);
                                       if (at && seconds(armGetSystemTick() - at) < 1.5) {
                                           toast = std::string("Performance overlay: ") +
                                                   level_name(g_changedTo.load(std::memory_order_relaxed));
                                       }
                                       return false;
                                   },
                                   [](float, float) { return false; }});
}

namespace {
std::atomic<uint64_t> g_compassSeen{0};  // the tick the compass was last seen drawn (pane draw hook)
std::atomic<float> g_compassTop{-1e9f};  // the highest top seen in this appearance (layout units, y up)
bool g_compassUp = false;                // (render thread) the box is above the compass now
}  // namespace

bool compass_watch() { return g_active && level() != kOff && corner() == kBottomLeft; }
void compass_drawn(float top_y) {
    g_compassSeen.store(armGetSystemTick(), std::memory_order_relaxed);
    float was = g_compassTop.load(std::memory_order_relaxed);
    while (top_y > was && !g_compassTop.compare_exchange_weak(was, top_y, std::memory_order_relaxed)) {}
}

namespace {
// the bottom-left inset now: up while the compass is drawn, down a second after it last was (a compass that flickers
// on and off keeps the box up: one move each way). Render thread
float bottom_left_inset(float normal) {
    const uint64_t seen = g_compassSeen.load(std::memory_order_relaxed);
    const bool drawn = seen && seconds(armGetSystemTick() - seen) < (g_compassUp ? kCompassHold : 0.1);
    if (drawn != g_compassUp) {
        g_compassUp = drawn;
        const float top = g_compassTop.exchange(-1e9f, std::memory_order_relaxed);
        if (drawn) LOG("[perf] overlay box up: the boat compass is drawn");
        else LOG("[perf] overlay box down: the boat compass went (its top at %.0f px up, in 1080 lines)",
                 top > -1e8f ? (top + 360.0f) * 1.5f : -1.0f);
    }
    return g_compassUp ? std::max(normal, kInsetBottomLeftCompass) : normal;
}
}  // namespace

void draw_picture(int ww, int wh, void (*draw)(const Picture& p, void* ctx), void* ctx) {
    g_windowH = wh;
    const int lvl = level();
    if (!g_active || lvl == kOff || overlay::is_open() || g_readout.snapshot().sequence == 0) return;
    std::lock_guard lk(g_picMu);
    const Painted& f = g_front;
    // (a picture of another level waits for its repaint, a few milliseconds away)
    if (f.w <= 0 || f.h <= 0 || f.level != lvl) return;
    CornerInsets ins = kInsets;
    if (gfxsw::gamepad_pip()) ins.y[kBottomRight] = kInsetBottomRightPip;
    if (corner() == kBottomLeft) {
        // (the owner, 22 Dec) only Simple and Detailed move up: Developer (687 px high on the console) lifted would cover
        // the d-pad items, so it stays in place over the compass
        const float lifted = bottom_left_inset(ins.y[kBottomLeft]);
        if (lvl < kDeveloper) ins.y[kBottomLeft] = lifted;
    }
    int x = 0, y = 0;
    Box::place_in(corner(), ins, ww, wh, f.box_w, f.box_h, &x, &y);
    static uint64_t drawn = 0;
    if (f.version != drawn) g_uploads++, drawn = f.version;
    draw(Picture{f.px.data(), f.w, f.h, x - f.bleed, y - f.bleed, f.version}, ctx);
}

// ---- the overlay's own thread: paints the box, and reads Detailed's clocks, battery and temperatures, so no service
// call ever runs on the host loop (input) or the game's threads. Before (21 Dec, on the host loop): 0.34 to 0.55 ms a
// read, worst 1.27 ms, once a second.
Thread g_reader;
bool g_readerMade = false;               // (host loop thread) created and started
std::atomic<bool> g_readerStop{false};
std::atomic<bool> g_readerRunning{false};

// one reading of the clocks, the battery and the temperatures, and its cost (in the log at the first and then once a
// minute). The temperatures through ts, a session per sensor (the SoC is the
// external sensor, the board the internal one), but each session kept open between reads; a session whose read fails
// is closed and opened again at the next read. The temperatures every 5 s (the owner, 22 Dec: a read of both takes
// about 3 ms on the console, sessions kept open or not); the clocks and the battery every second. The battery: psm; a
// failed start or read shows "Battery n/a" (logged with its result once, and again when it changes)
void read_once(uint64_t start, const char* where) {
    static std::atomic<bool> psmTried{false}, psm{false};
    static bool tsTried = false;
    static double worstMs = 0, worstTempMs = 0, lastTempMs = -1;
    static uint64_t lastReport = 0, lastTemps = 0;
    uint32_t mhz[3] = {};
    if (gfxsw::clock_mhz(mhz)) {
        g_cpuMhz.store(mhz[0], std::memory_order_relaxed);
        g_gpuMhz.store(mhz[1], std::memory_order_relaxed);
        g_memMhz.store(mhz[2], std::memory_order_relaxed);
    }
    static Result psmRc = 0, lastPsmRc = 1;
    if (!psmTried.exchange(true)) {
        psmRc = psmInitialize();
        psm = R_SUCCEEDED(psmRc);
    }
    u32 pct = 0;
    PsmChargerType charger = PsmChargerType_Unconnected;
    Result rc = psm ? psmGetBatteryChargePercentage(&pct) : psmRc;
    if (psm && R_SUCCEEDED(rc)) rc = psmGetChargerType(&charger);
    if (R_SUCCEEDED(rc)) {
        g_batteryPct.store(int(std::min<u32>(pct, 100)), std::memory_order_relaxed);
        g_charging.store(charger == PsmChargerType_Unconnected ? 0 : 1, std::memory_order_relaxed);
    } else {
        g_batteryPct.store(sw2::perf::kBatteryFailed, std::memory_order_relaxed);
        g_charging.store(-1, std::memory_order_relaxed);
    }
    if (rc != lastPsmRc) {
        lastPsmRc = rc;
        if (R_FAILED(rc))
            LOG("[perf] battery: %s result 0x%x (module %u, description %u): Detailed shows Battery n/a",
                psm ? "the read's" : "the battery service (psmInitialize)", unsigned(rc), unsigned(R_MODULE(rc)),
                unsigned(R_DESCRIPTION(rc)));
        else LOG("[perf] battery: read (%u%%)", unsigned(pct));
    }
    if (!tsTried) {
        tsTried = true;
        const Result rc = tsInitialize();
        g_tsOpen = R_SUCCEEDED(rc);
        if (!g_tsOpen) LOG("[perf] temperature service: result 0x%x (Detailed shows n/a)", unsigned(rc));
    }
    const u32 devices[2] = {TsDeviceCode_LocationExternal, TsDeviceCode_LocationInternal};  // SoC, board
    std::atomic<float>* const out[2] = {&g_socTemp, &g_boardTemp};
    const bool temps = !lastTemps || seconds(start - lastTemps) >= 5.0;
    const uint64_t t0 = armGetSystemTick();
    if (temps) lastTemps = start;
    for (int i = 0; i < 2 && temps; i++) {
        float c = kReadFailed;
        if (g_tsOpen && !g_tsSessionOpen[i]) g_tsSessionOpen[i] = R_SUCCEEDED(tsOpenSession(&g_tsSession[i], devices[i]));
        if (g_tsSessionOpen[i]) {
            float t = 0;
            if (R_SUCCEEDED(tsSessionGetTemperature(&g_tsSession[i], &t)) && t > -100.0f && t < 200.0f) {
                c = t;
            } else {
                tsSessionClose(&g_tsSession[i]);  // (opened again at the next read)
                g_tsSessionOpen[i] = false;
            }
        }
        out[i]->store(c, std::memory_order_relaxed);
    }
    const uint64_t t1 = armGetSystemTick();
    const double ms = seconds(t0 - start) * 1000.0;
    worstMs = std::max(worstMs, ms);
    if (temps) lastTempMs = seconds(t1 - t0) * 1000.0, worstTempMs = std::max(worstTempMs, lastTempMs);
    if (!lastReport || seconds(start - lastReport) >= 60.0) {
        LOG("[perf] clocks and battery read on %s in %.3f ms (worst %.3f ms since the last report); temperatures, every "
            "5 s, in %.3f ms (worst %.3f ms)", where, ms, worstMs, lastTempMs, worstTempMs);
        lastReport = start, worstMs = 0, worstTempMs = 0;
    }
}

void reader_main(void*) {
    uint64_t lastRead = 0;
    while (!g_readerStop.load(std::memory_order_acquire)) {
        {
            // a request to paint, or a tenth of a second (a stop is seen soon; the reads stay once a second)
            std::unique_lock lk(g_reqMu);
            g_reqCv.wait_for(lk, std::chrono::milliseconds(100),
                             [] { return g_req.pending || g_readerStop.load(std::memory_order_relaxed); });
        }
        if (g_readerStop.load(std::memory_order_acquire)) break;
        paint_pending();
        if (level() < kDetailed) continue;
        const uint64_t now = armGetSystemTick();
        if (lastRead && seconds(now - lastRead) < 1.0) continue;
        lastRead = now;
        if (g_readInline.load(std::memory_order_relaxed)) continue;  // (test: the host loop reads)
        read_once(now, "the overlay's own thread");
    }
    g_readerRunning.store(false, std::memory_order_release);
}

// "perf cores": each thread's CPU time on each core since the last call (the kernel's per-core tick count of a thread,
// svcGetInfo ThreadTickCount), and the cores it may use (its affinity mask)
std::string cores_report() {
    struct Seen {
        const char* name;
        uint64_t last[8];
    };
    static Seen seen[3] = {{"game", {}}, {"render", {}}, {"overlay", {}}};
    static uint64_t lastAt = 0;
    const uint64_t now = armGetSystemTick();
    const double span = lastAt ? seconds(now - lastAt) : 0;
    lastAt = now;
    const Handle handles[3] = {Handle(thread_sampler::handle_of("game")), Handle(thread_sampler::handle_of("render")),
                               g_readerMade ? g_reader.handle : Handle(0)};
    std::string out;
    char b[160];
    snprintf(b, sizeof b, "over %.1f s (CPU time per core, %% of that span; the first call starts the count)\n", span);
    out += b;
    for (int i = 0; i < 3; i++) {
        if (!handles[i]) {
            out += std::string(seen[i].name) + ": no thread\n";
            continue;
        }
        s32 pref = -1;
        u64 mask = 0;
        svcGetThreadCoreMask(&pref, &mask, handles[i]);
        snprintf(b, sizeof b, "%s: preferred core %d, may run on 0x%llx;", seen[i].name, int(pref), (unsigned long long)mask);
        out += b;
        for (int c = 0; c < 6; c++) {
            u64 ticks = 0;
            if (R_FAILED(svcGetInfo(&ticks, InfoType_ThreadTickCount, handles[i], u64(c)))) continue;
            const uint64_t d = ticks - seen[i].last[c];
            seen[i].last[c] = ticks;
            if (span > 0) {
                snprintf(b, sizeof b, " core %d %.1f%%", c, 100.0 * seconds(d) / span);
                out += b;
            }
        }
        out += "\n";
    }
    LOG("[perf] cores: %s", out.c_str());
    return out;
}

void host_tick() {
    if (g_readInline.load(std::memory_order_relaxed) && level() >= kDetailed) {
        static uint64_t last = 0;
        const uint64_t now = armGetSystemTick();
        if (!last || seconds(now - last) >= 1.0) last = now, read_once(now, "the host loop (test)");
    }
    if (g_readerMade || g_readerStop.load(std::memory_order_relaxed) || level() < kSimple) return;
    // the lowest priority the app has (0x3B, as the background shader list), on core 3 when the process has it (no
    // game thread runs there), else core 0 (the game's main thread has core 1, the renderer core 2). Its stack holds the
    // painter's own (stb_truetype's glyph work is on the heap)
    const int core = cores::core3() ? 3 : 0;
    g_readerRunning.store(true, std::memory_order_release);
    Result rc = threadCreate(&g_reader, reader_main, nullptr, nullptr, 128 * 1024, 0x3B, core);
    if (R_SUCCEEDED(rc)) {
        rc = threadStart(&g_reader);
        if (R_FAILED(rc)) threadClose(&g_reader);
    }
    g_readerMade = true;  // (tried once: a failure leaves the overlay without its box, nothing more)
    if (R_FAILED(rc)) {
        g_readerRunning.store(false, std::memory_order_release);
        g_readerMade = false;
        g_readerStop.store(true, std::memory_order_relaxed);  // (not tried again)
        LOG("[perf] cannot start the overlay's thread: result 0x%x (no box, and Detailed shows no clocks or battery)",
            unsigned(rc));
        return;
    }
    LOG("[perf] the overlay's thread started on core %d (lowest priority): it paints the box and reads the clocks, "
        "battery and temperatures", core);
}

void note_host_pass_ns(uint64_t ns) {
    static uint64_t since = 0, sum = 0, worst = 0;
    static uint32_t passes = 0, over1 = 0;
    if (level() < kDetailed) {
        since = 0;
        return;
    }
    const uint64_t now = armGetSystemTick();
    if (!since) since = now, sum = worst = 0, passes = over1 = 0;
    sum += ns, worst = std::max(worst, ns), passes++;
    if (ns > 1000000) over1++;
    if (seconds(now - since) >= 10.0) {
        LOG("[perf] host loop (input): %u passes, work per pass mean %.3f ms, worst %.3f ms, %u over 1 ms (reads on %s)",
            unsigned(passes), double(sum) / 1e6 / passes, double(worst) / 1e6, unsigned(over1),
            g_readInline.load() ? "the host loop (test)" : "the overlay's own thread");
        since = now, sum = worst = 0, passes = over1 = 0;
    }
}

bool stop_reader(int timeoutMs) {
    g_readerStop.store(true, std::memory_order_release);
    {
        std::lock_guard lk(g_reqMu);
        g_reqCv.notify_all();
    }
    if (!g_readerMade) return true;
    const uint64_t until = armGetSystemTick() + armNsToTicks(uint64_t(timeoutMs) * 1000000ull);
    while (g_readerRunning.load(std::memory_order_acquire) && armGetSystemTick() < until) svcSleepThread(10'000'000);
    if (g_readerRunning.load(std::memory_order_acquire)) {
        LOG("[quit] performance overlay's thread: STILL RUNNING after %d ms", timeoutMs);
        return false;
    }
    threadWaitForExit(&g_reader);
    threadClose(&g_reader);
    g_readerMade = false;
    // the services it opened, closed (the quit's own plExit and psmExit close the rest): the temperature sessions first
    int sessions = 0;
    for (int i = 0; i < 2; i++)
        if (g_tsSessionOpen[i]) tsSessionClose(&g_tsSession[i]), g_tsSessionOpen[i] = false, sessions++;
    if (sessions) LOG("[quit] performance overlay: %d temperature session(s) closed", sessions);
    if (g_tsOpen) tsExit(), g_tsOpen = false;
    if (g_plOpen) plExit(), g_plOpen = false;
    LOG("[quit] performance overlay's thread: ended");
    return true;
}

void note_overlay_ns(uint64_t ns) {
    static double sum = 0, worst = 0;
    static int frames = 0;
    static uint32_t uploads0 = 0, paints0 = 0;
    static uint64_t since = 0, paintNs0 = 0;
    if (!g_active || overlay::is_open()) return;  // (the menu's own drawing is not the overlay's)
    const double ms = double(ns) / 1e6;
    g_overlayAvgMs = g_overlayAvgMs >= 0 ? g_overlayAvgMs * 0.95 + ms * 0.05 : ms;
    {
        // Developer's worst: of the last full 2 s
        static double windowWorst = 0;
        static uint64_t windowStart = 0;
        const uint64_t t = armGetSystemTick();
        if (!windowStart) windowStart = t;
        windowWorst = std::max(windowWorst, ms);
        if (seconds(t - windowStart) >= 2.0) g_overlayWorstMs = windowWorst, windowWorst = 0, windowStart = t;
    }
    // every 10 s with the box shown: its mean and worst frame on this thread, the frames that uploaded a new picture,
    // and the painting on the overlay's thread
    if (level() == kOff) return;
    const uint64_t now = armGetSystemTick();
    // a new level or look starts its own count (a line never mixes two)
    static int shownAs = -1;
    if (const int as = level() * 4 + style() * 2 + ink(); as != shownAs) shownAs = as, since = 0, sum = worst = 0, frames = 0;
    if (!since) {
        since = now, uploads0 = g_uploads, paints0 = g_paints.load(), paintNs0 = g_paintNs.load();
        g_paintWorstNs.store(0);
    }
    sum += ms, worst = std::max(worst, ms), frames++;
    if (seconds(now - since) >= 10.0) {
        const uint32_t paints = g_paints.load() - paints0;
        const uint64_t paintNs = g_paintNs.load() - paintNs0;
        LOG("[perf] overlay drawing (%s, %s, %s): mean %.3f ms, worst %.3f ms over %d frames on the render thread, a new "
            "picture uploaded in %u of them; painted %u times on the overlay's thread, mean %.3f ms, worst %.3f ms",
            level_name(level()), style_name(style()), ink_name(ink()), sum / frames, worst, frames,
            unsigned(g_uploads - uploads0), unsigned(paints), paints ? double(paintNs) / 1e6 / paints : 0.0,
            double(g_paintWorstNs.load()) / 1e6);
        sum = 0, worst = 0, frames = 0, since = now;
        uploads0 = g_uploads, paints0 = g_paints.load(), paintNs0 = g_paintNs.load();
        g_paintWorstNs.store(0);
    }
}

void frame_shown(uint64_t ns) {
    // (local, 22 Dec 2026) the frame times where the frames leave for the screen (before: at the render thread's
    // present, where a step's logic frame comes 14.8 ms after the one before it and its in-between frames 9.3 ms, at
    // Windfall at the 120 setting, while the display gets them 11.05 ms apart, sd 0.27: round2\results.md)
    static uint64_t last = 0;
    if (!g_active) {
        last = 0;
        return;
    }
    if (last && ns > last) g_readout.add_frame(seconds(armGetSystemTick()), float(double(ns - last) / 1e6));
    last = ns;
}

void on_present() {
    const bool on = level() > 0 || log_on();
    if (!on) {
        if (g_active) {
            g_active = false;
            g_readout.reset();
            g_lastTick = 0;
            g_lastLog = -1;
            g_lastGraph = -1;
            g_overlayAvgMs = -1;
            g_overlayWorstMs = -1;
        }
        return;
    }
    g_active = true;
    const uint64_t tick = armGetSystemTick();
    const double now = seconds(tick);
    g_lastTick = tick;
    // a repaint when the box's level, look or window changed (the settings are any-thread), or for the graph
    const int lvl = level();
    const int wh = g_windowH;  // (0 until the renderer first asks for the box: then a repaint for its height)
    static int sentLevel = -1, sentStyle = -1, sentInk = -1, sentH = -1;
    const bool changed = lvl != sentLevel || style() != sentStyle || ink() != sentInk || wh != sentH;
    if (!g_readout.due(now)) {
        const Snapshot& s = g_readout.snapshot();
        if (lvl > 0 && s.sequence && (changed || (lvl >= kDetailed && now - g_lastGraph >= kGraphEvery))) {
            request_paint(s, now, lvl, wh);
            g_lastGraph = now, sentLevel = lvl, sentStyle = style(), sentInk = ink(), sentH = wh;
        }
        return;
    }
    const Snapshot& s = g_readout.update(now, gather());
    if (lvl > 0) {
        request_paint(s, now, lvl, wh);
        g_lastGraph = now, sentLevel = lvl, sentStyle = style(), sentInk = ink(), sentH = wh;
    }
    if (g_lastLog < 0 || now - g_lastLog >= 0.95) {
        g_lastLog = now;
        char line[768];
        log_line(s, line, sizeof line);
        LOG("[perf] %s", line);
        std::lock_guard lk(g_lineMu);
        g_lastLine = line;
    }
}
}  // namespace perf_overlay

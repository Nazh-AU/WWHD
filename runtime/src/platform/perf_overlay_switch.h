// (this fork, 2026-12-21) The performance overlay on the Switch: WWHD's adapter for the shared brain
// (perf_overlay/sw2_perf_readout.hpp). It collects the readings the game already measures (the game thread per update and
// in-between frame, the game logic alone, the render thread, the GPU's own work, the pacing tier, the mode and the big
// switches), feeds them to the brain twice a second and writes the same readings to the log once a second ("[perf] ...").
// The box (perf_overlay/sw2_perf_box.hpp, 22 Dec 2026; Dear ImGui drew it before) is painted on the overlay's own thread
// from each reading (and, at Detailed and above, ten times a second for the graph) and drawn by the renderer as one
// picture in the corner chosen while the menu is closed (draw_picture).
//
// Levels (settings.ini switchPerfOverlay, 0 by default): 0 off, 1 Simple (fps, smoothness, what limits the game),
// 2 Detailed, 3 Developer. It replaced the old "Frame rate counter" (switchFpsCounter: a saved Frame rate is Simple,
// Frame rate and load is Developer). Turned on from the Video tab or with Minus held and the right stick clicked
// (input_switch.cpp). switchPerfLog=1 (Dev tab) writes the log line with the overlay off. Off: nothing is read.
// switchPerfCorner (Video tab): the box's corner, 0 top left, 1 top right, 2 bottom left (the default: clear of the
// hearts, the magic meter and the d-pad's items), 3 bottom right; each corner's distances from the edges are WWHD's
// (kInsets in the .cpp, measured on the console's picture). switchPerfStyle (Video tab): 0 Open (no box: the text on
// the game with a soft shadow and nothing behind it, the default), 1 Panel (a dark translucent box); switchPerfInk: the
// text's colour, 0 white (the default), 1 warm yellow.
// Debug server (tests): "perf" (the level, the corner and the last reading's line), "perf level N", "perf corner N",
// "perf style N", "perf ink N", "perf log 0|1" (switchPerfLog), "perf cores" (where the game, render and overlay
// threads ran since the last "perf cores": each one's CPU time per core, from the kernel), "perf reader host|thread"
// (the clock and battery reads on the host loop as before 21 Dec, to measure; or their thread).
#pragma once
#include <cstdint>

namespace perf_overlay {
constexpr int kOff = 0, kSimple = 1, kDetailed = 2, kDeveloper = 3;
// the highest level this build offers (Simple, Detailed and Developer are built in that order)
constexpr int kBuiltLevel = kDeveloper;

int level();            // the level shown now (any thread)
void set_level(int l);  // and saved (any thread)
void cycle();           // the button combo: the next level (Developer only with developer options), then off
int max_level();        // what the menu and the combo offer now
int corner();           // switchPerfCorner, 0..3
void set_corner(int c); // and saved (any thread)
bool log_on();          // switchPerfLog: the log line with the overlay off
void set_log(bool on);  // and saved
int style();             // switchPerfStyle: 0 Open, 1 Panel
void set_style(int s);   // and saved (any thread)
int ink();               // switchPerfInk: 0 white, 1 warm yellow
void set_ink(int i);     // and saved

void apply_saved();  // at start (settings_switch.cpp): the saved level, or the old counter's setting carried over
void register_layer();  // overlay_switch::register_ext: the box over the game
// the host loop thread (backend.cpp run_main_loop, every ~4 ms): starts, the first time the overlay is shown, its own
// thread (lowest priority, core 3 when the process has it, else 0). It paints the box, and while Detailed or Developer
// is shown reads the clocks (the clkrst sessions the stats line uses), the battery (psm) and the SoC and board
// temperatures (ts) once a second. The host loop itself (input) and the game's threads never wait on a service call.
void host_tick();
// at quit, before the services close (backend.cpp, as the host loop ends): the reader ended; false if it is still
// running after timeoutMs
bool stop_reader(int timeoutMs);
// the host loop's work in one pass (input and the rest, its sleep not counted), in ns: every 10 s in the log while
// Detailed is shown (worst, mean, passes over 1 ms)
void note_host_pass_ns(uint64_t ns);
// render thread, once per frame shown (gfx/deko backend.cpp present, after the flip)
void on_present();
// (local, 22 Dec 2026) a frame on its way to the screen: the later of its hand-over to the display and its GPU finish
// less one display refresh (backend.cpp shown_frames; ns: the renderer's now_ns units). The overlay's frame times are taken here, not at the
// render thread's present: a frame held for even delivery left at its time (render thread)
void frame_shown(uint64_t ns);
// render thread, once per frame: the box's drawing this frame (draw_picture with its upload and draw), in ns
void note_overlay_ns(uint64_t ns);
// render thread, in the present pass after the game's picture: the box's latest picture, placed in its corner of the
// ww x wh window, given to `draw` while it is held (the painter cannot change it meanwhile); nothing when the box is
// off, not painted yet or the menu is open. Its size travels with its pixels, so a box that grows is never drawn
// at the old size.
struct Picture {
    const uint32_t* px;  // w x h, straight-alpha RGBA
    int w, h, x, y;      // (x, y: its top left in the window)
    uint64_t version;    // changes with the pixels
};
void draw_picture(int ww, int wh, void (*draw)(const Picture& p, void* ctx), void* ctx);
// (bottom-left corner) the game's boat compass and clock (Main HUD's L_CompassClock_00), seen drawn: the box moves up
// above it while it is, and back down a second after it last was. compass_watch: the pane draw hook should look
// (the box is shown in the bottom-left corner); compass_drawn: it saw the part drawn to the TV with something visible
// in it, whose top is top_y (layout units, 720 high, y up from the centre; -1e9 if none was measured). Any thread
bool compass_watch();
void compass_drawn(float top_y);
}  // namespace perf_overlay

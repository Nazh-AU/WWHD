// (this fork) weak stand-ins for the fork's mods (mods/mods.h) in tests that link manager.cpp, mods.cpp, quick_use.cpp,
// button_glyphs.cpp or the pad's HLE without them: each switch keeps what it is set to, each hook does nothing.
// A test that links the real file gets the real definition. fork_test_stubs.cpp has the rest.
#include <cstdint>
#include <string>

#include "input.h"
#include "mods/camera_distance.h"
#include "mods/hud_visibility.h"
#include "mods/mods.h"
#include "runtime.h"

#define WEAK __attribute__((weak))
#define SWITCH(name) \
    static bool g_##name = false; \
    WEAK bool name() { return g_##name; } \
    WEAK void set_##name(bool on) { g_##name = on; }

WEAK void log_flush() {}
namespace game_glyph {
struct Bitmap;
WEAK bool read_sheet_page(uint32_t, uint32_t, Bitmap&) { return false; }
}
namespace game_look {
WEAK uint32_t layout_root(uint32_t) { return 0; }
WEAK uint32_t find_pane(uint32_t, const std::string&) { return 0; }
}
namespace mods {
SWITCH(aim_controls)
SWITCH(black_fades)
SWITCH(dpad_items)
SWITCH(dropped_items_stay)
SWITCH(plain_a_button)
SWITCH(finishing_pause_changed)
SWITCH(no_frame_blur)
SWITCH(port_wording)
SWITCH(quick_songs)
SWITCH(soft_chest_light)
static FinishingPause g_pause = FinishingPause::kOff;
WEAK FinishingPause finishing_pause_choice() { return g_pause; }
WEAK void set_finishing_pause_choice(FinishingPause p) { g_pause = p; }
WEAK FinishingPause finishing_pause() { return g_finishing_pause_changed ? g_pause : FinishingPause::kOriginal; }
WEAK void set_fast_scenes_speed(unsigned) {}
WEAK void set_quick_doors_speed(unsigned) {}
WEAK GameUi game_ui_now() { return {}; }
WEAK bool infinite(int) { return false; }
WEAK int aim_controls_before_input(uint32_t) { return -1; }
WEAK void aim_controls_restore_input(int) {}
WEAK void aim_controls_after_input(Cpu*, uint32_t) {}
WEAK void aim_controls_hud(uint32_t) {}
WEAK void aim_controls_boomerang_release(Cpu*) {}
WEAK void aim_controls_pad(input::PadState&) {}
WEAK void aim_controls_service(Cpu*) {}
WEAK void aim_controls_reset() {}
WEAK void dpad_items_after_input(Cpu*, uint32_t) {}
WEAK void dpad_items_boomerang_release(Cpu*) {}
WEAK void dpad_items_pad(input::PadState&, bool) {}
WEAK void quick_songs_pad(input::PadState&, bool) {}
WEAK void play_presses_only(input::PadState&, uint32_t&, bool) {}
WEAK bool dpad_items_blue_root(uint32_t) { return false; }
WEAK bool dpad_items_log_on() { return false; }
WEAK int dpad_items_menu_tab() { return -1; }
WEAK bool dpad_items_prompts_down() { return false; }
WEAK bool dpad_items_switch_dpad() { return false; }
WEAK CameraDistanceScope::CameraDistanceScope(uint32_t, camera_distance::Engine, bool) {}
WEAK CameraDistanceScope::~CameraDistanceScope() {}
WEAK void camera_distance_ride_observe(uint32_t, uint32_t) {}
}  // namespace mods

// (this fork) weak stand-ins for fork symbols that upstream's tests don't link: the main-thread HLE marker
// (runtime.h HleMark, threads.cpp), the warp tour's clock (mods.cpp), the command staging hand-over
// (gx2_core.cpp), the layout hook's HUD-mark question (renderer.cpp), the screen-mode hooks (screen_mode.cpp) and the guest-mod hook check (guest_builtin.cpp).
// A test that links the real file gets the real definition.
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

struct Cpu;
struct WWHDGuestModuleV1;

__attribute__((weak)) std::atomic<const char*> g_main_hle{nullptr};
__attribute__((weak)) std::atomic<bool> g_main_sampler_on{false};
namespace mods { __attribute__((weak)) double game_time() { return 0; } }
namespace gx2 { __attribute__((weak)) void publish_staged() {} }
namespace render { __attribute__((weak)) bool hud_marks_wanted() { return false; } }  // (#58, renderer.cpp)
namespace screen_mode { __attribute__((weak)) bool hidden_pane(uint32_t) { return false; } }
namespace guestbuiltin {
__attribute__((weak)) bool hooks_checked(const WWHDGuestModuleV1&, std::string&) { return true; }
}
extern "C" __attribute__((weak)) void f_02618094_orig(Cpu*) {}
// D-pad items and the menu's prompts as aspect.cpp asks them (mods/dpad_items.cpp, button_glyphs.cpp): the mod off
namespace shared_patch { struct Held; }
namespace button_glyphs { __attribute__((weak)) bool guide_shift(uint32_t, float&, float&) { return false; } }
namespace mods {
__attribute__((weak)) bool aim_controls_pane(uint32_t, bool (*)(uint32_t)) { return false; }  // Use items with R (aim_controls.cpp)
__attribute__((weak)) bool dpad_items_arrow_part(uint32_t, float&, float&, float&, float&, float&) { return false; }
__attribute__((weak)) uint32_t dpad_items_glow_first(uint32_t) { return 0; }
__attribute__((weak)) bool dpad_items_hide_pane(uint32_t) { return false; }
__attribute__((weak)) bool dpad_items_hud_scale(uint32_t, float&) { return false; }
__attribute__((weak)) bool dpad_items_hud_shift(uint32_t, float&, float&) { return false; }
__attribute__((weak)) bool dpad_items_pane(uint32_t, bool (*)(uint32_t)) { return false; }
__attribute__((weak)) void dpad_items_recolour(uint32_t, std::vector<shared_patch::Held>&) {}
__attribute__((weak)) bool plain_a_seat(uint32_t) { return false; }  // Plain A button (aim_controls.cpp)
}

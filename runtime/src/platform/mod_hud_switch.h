// (this fork) The boost ring and the climb wheel on the Switch, as a frame layer of the overlay (mod_hud_switch.cpp).
#pragma once

#include <cstdint>

namespace mod_hud {
bool wanted();                // render thread, every present: one of them is visible this frame
void draw(float w, float h);  // inside the overlay's Dear ImGui frame; `w` x `h` the display in ImGui units

// Where the wheels go (setting "Stamina wheel position", settings.ini switchStaminaWheel: magic, link or head;
// beside the magic meter when not set)
enum Place : int { kBesideMagic = 0, kBesideLink = 1, kAboveHead = 2 };
Place place();
void set_place(Place p);  // saved
// aspect.cpp's Pane::Draw hook, only while place() is kBesideMagic: the magic meter's frame (MagicBar_00's
// W_MagicBase_00, or W_MagicBase_01 for the double meter) is drawn; `root` its layout's root, `tv` a TV layout
bool watching();
void magic_frame_drawn(uint32_t pane, uint32_t root, bool tv);
}  // namespace mod_hud

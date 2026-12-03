// (this fork) The boost ring and the climb wheel on the Switch, as a frame layer of the overlay (mod_hud_switch.cpp).
#pragma once

namespace mod_hud {
bool wanted();                // render thread, every present: one of them is visible this frame
void draw(float w, float h);  // inside the overlay's Dear ImGui frame; `w` x `h` the display in ImGui units
}  // namespace mod_hud

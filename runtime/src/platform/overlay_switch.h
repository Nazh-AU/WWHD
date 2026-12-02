// SwitchWakerHD (this fork): the settings overlay's Switch parts (overlay_switch.cpp), registered through
// upstream's overlay/extensions.h: the Picture, Speed, Controls, Warp and Dev tabs (Graphics, Display and Controls hidden), the
// console's font, the TV / GamePad shortcut, the system keyboard for text fields and the Prepare graphics /
// first-start screens over the game.
#pragma once

namespace overlay_switch {
void register_ext();  // main_switch::start(), before the overlay's first frame
// ZL + ZR + Minus (the TV / GamePad picture switch) works: with developer options shown, or a controller choice other
// than the single screen. In single screen the TV picture is only the game's "playing on the Wii U GamePad" notice,
// which a player could reach by accident (ZL and ZR held while aiming, then Minus); any thread
bool screen_swap_allowed();
}  // namespace overlay_switch

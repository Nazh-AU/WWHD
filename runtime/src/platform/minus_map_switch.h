// (this fork) A tap of Minus opens the in-game menu on its MAP tab (the sea chart, or the dungeon map in a dungeon);
// Plus stays the item menu. The tap reaches the game as Plus after Minus is let go (input_switch.cpp); this sets
// the menu's next tab (hdIngameUi_c +0x228, MAP = 1, as story_chart.cpp's open_in_list) for that opening only and
// puts the game's value back when the menu closes. Single screen with the controller as the GamePad only.
#pragma once

struct Cpu;

namespace minus_map {
void request();  // host loop (input::update): a Minus tap was sent as Plus
void frame(Cpu* c);  // game thread, at the frame boundary (interp.cpp, after ss::service)
}  // namespace minus_map

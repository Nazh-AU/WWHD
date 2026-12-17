#pragma once
namespace input {
// Main thread (Switch host loop): read the controllers, show a pending software keyboard.
void update();
void stop_rumble();  // the motors still (the host loop ends)
// (debug server "touch" / "drag", 17 Dec 2026, D-pad items round 7) a finger on the touch screen, in its 1280 x 720
// pixels: down at (x0, y0) for hold_ms, then moved to (x1, y1) over move_ms, held there end_ms, then lifted.
// up_now: the finger lifted at once. Read as the panel's own touch (only while the window shows the GamePad picture).
void debug_touch(float x0, float y0, float x1, float y1, int hold_ms, int move_ms, int end_ms);
void debug_touch_up();
}

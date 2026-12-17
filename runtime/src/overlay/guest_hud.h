#pragma once
#include <cstdint>
struct ImDrawData;
struct ImDrawList;
struct ImDrawCmd;
namespace overlay::guesthud {
bool active(); // includes renderer texture retirement work
// physical presentation pixels: the TV picture (the file select's quit button) and the game's picture
// (gfx::game_picture_box: the code mods' TV layer; the GamePad picture in One screen mode's Off-TV Play)
void set_regions(float tv_x,float tv_y,float tv_width,float tv_height,bool tv_visible,
                 float x,float y,float width,float height,bool visible);
// the mods' drawings over the TV picture start (data 1) and end (data 0): deko3d draws them into the game's picture
// before the picture adjustments and Night mode (gfx/deko/backend.cpp); the other renderers skip the marker
void layer_callback(const ImDrawList*,const ImDrawCmd*);
void blend_callback(const ImDrawList*,const ImDrawCmd*); // backend-recognized blend marker: its data is the hud::Blend
bool image_texture(uint64_t id); // PNG samples are display-encoded
void backend_destroyed(); // after the backend releases registered GPU textures
void frame();  // after ImGui::NewFrame(), before ImGui::Render()
ImDrawData* gamepad_frame(float width,float height); // copied draw data, valid until next call
ImDrawData* gamepad_region(float target_width,float target_height,float x,float y,float width,float height,float opacity);
}

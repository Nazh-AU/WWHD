#pragma once
// (local, diagnostic) WWHD_LATE_READ_DIAG=1 ([dev], off by default; 2026-11-29, the boat-shop shadow bands): guest
// data the render thread reads when it executes a command, rewritten between the game queuing the command and the
// render thread executing it. On one pass in 30 (=2: every pass), the game thread hashes, when it queues the command:
// - a display list called from the command stream (its command words: register constants, draws, nested calls);
// - a direct draw's vertex buffers (each distinct buffer once a pass, at most 256 KiB of it) and index range;
// and an OP_LATE_CHECK with the hash goes in front of the command; the render thread hashes the same bytes when it
// gets there and counts the differences. Textures: the render thread's uploads of textures whose contents changed,
// counted per address. A [latediag] line every 600 passes, and up to 40 lines naming a changed list or buffer.
// =3: every pass, and also the vertex buffers and index ranges the draws inside each called display list use (its
// command words parsed at the call, nested calls followed; the vertex buffer slots start as the game has them bound
// at the call, the list's own binds on top).
// Limits (=1, =2): display lists called from inside a list, and vertex data of draws inside lists, not checked.
#include <cstdint>

namespace gx2 {
bool late_diag_on();
void late_diag_pass();  // main thread, a pass's start (interp.cpp): the sampled pass, the report
// game threads
void late_diag_recording(uint32_t start);                     // GX2BeginDisplayListEx
void late_diag_call(uint32_t list, uint32_t size);            // a display-list call from the command stream
void late_diag_attrib(uint32_t index, uint32_t addr, uint32_t size);  // GX2SetAttribBuffer
void late_diag_draw(bool indexed, uint32_t count, uint32_t indexType, uint32_t indexAddr);  // a direct draw
// render thread
void late_diag_check(const uint32_t* p, uint32_t n);          // OP_LATE_CHECK
void late_diag_upload(uint32_t addr, uint32_t w, uint32_t h, uint32_t format);  // a changed texture uploaded
}  // namespace gx2

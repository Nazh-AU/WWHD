// SwitchWakerHD (this fork): the Switch parts of core.cpp (core_switch.cpp): the guest memory window.
// The buffered SD-card log (log_flush, heap_never_used_mib, log_heap: runtime.h) and the pthread/thrd wraps
// live there too and need no call.
#pragma once

#include <cstdint>

namespace core_switch {
void init_memory();  // mem::init(): back the guest ranges in a reserved 4 GiB code-memory window

// (local, quit to hbmenu) the return to the homebrew loader (gfx/deko/backend.cpp quit_to_loader):
// release_guest_memory gives the guest window's memory back as it was, for the loader's next program
void release_guest_memory();
void stop_log_writer();  // (local, quit to hbmenu) the log's writer thread ends; later lines go straight to the file
}  // namespace core_switch

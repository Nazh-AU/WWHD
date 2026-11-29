// The game's side of the debug server (debug_server.h): the Switch tab's "Debug server (network)" setting
// (settings.ini switchDebugServer=1; off by default) starts it at boot on port 6543, with the commands info,
// warps, warp, shot, reload and quit (debug_switch.cpp).
#pragma once

namespace debug_switch {
void start();           // main(), first thing once the log is open
bool quit_requested();  // the host loop ends ("quit")
void request_quit();    // (Settings > Quit Game)
// (local, unattended restart) quit and have the homebrew loader start this NRO again at once (hbloader's
// next-load, envSetNextLoad), without hbmenu and without holding R on the host title. `why` = the argument line
// the next start gets after the NRO's path. false (nothing done) when the program was not started by a loader that
// offers next-load: the caller falls back (appletRestartProgram, or the player relaunches)
bool relaunch_through_loader(const char* why);
bool running();         // the server was started this session
int port();
}  // namespace debug_switch

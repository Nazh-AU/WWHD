// Settings > Quit Game (issue #231): a way to end the game from inside it, for a Steam Deck in Gaming
// Mode or an Android handheld played with a controller, where there is no window to close. The button
// sits in the Settings window's bottom row on every tab; it asks "Quit Wind Waker HD?" (the macOS quit
// prompt's wording, quit_prompt.h) with Cancel (first, in focus) and Quit, before the host quits the
// way closing the TV window (or the app menu's Quit) does (hostui::quit). Kept free of the game so
// runtime/tools/quit_menu_ui_test.cpp can drive it offscreen.
#pragma once
#include "../menu_i18n.h"
#include "../quit_prompt.h"
#include "imgui.h"
#include <algorithm>
#include <cstdio>
#include "popup.h"

namespace overlay::quit {
enum class Answer { None, Quit, Cancel, Restart };  // (local, Switch) Restart: the Shortcuts popup's A
constexpr const char* kButton = "Quit Game";
constexpr const char* kQuit = "Quit##quit_game";
constexpr const char* kCancel = "Cancel##quit_game";
// (local, Switch) the Shortcuts popup's Night mode button: set by overlay.cpp (this header stays free of the game)
inline bool (*g_night_get)() = nullptr;
inline void (*g_night_set)(bool on) = nullptr;
// (local, Switch) the game's own picture of a face button (action 0 A .. 3 Y), as the HUD shows it: set by
// overlay.cpp (file_select_quit::face_icon); false when it drew nothing
inline bool (*g_face_icon)(ImDrawList* d, int action, ImVec2 center, float radius) = nullptr;

// The Settings window's bottom row (the page above ends one row higher): Quit Game at the right; with
// close (Android: no window close button there) a wide Close Settings before it. Returns true when
// Quit Game was chosen; *close is set when Close Settings was.
inline bool bottom_row(bool with_close, bool* close) {
    const ImGuiStyle& st = ImGui::GetStyle();
    const char* button = menu_i18n::tr(kButton);
    const float w = ImGui::CalcTextSize(button, nullptr, true).x + st.FramePadding.x * 2 + ImGui::GetFontSize() * 2;
    if (with_close) {
        if (ImGui::Button(menu_i18n::tr("Close Settings"), ImVec2(-(w + st.ItemSpacing.x), 0)) && close) *close = true;
        ImGui::SameLine();
    } else {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - w);
    }
    return ImGui::Button(button, ImVec2(w, 0));
}

#ifdef __SWITCH__
// (local, Switch) one shortcut in the Shortcuts popup: the controller button that does it, as the HUD shows it (the
// game's own button picture; until the game's icon font is read, a grey plate with a darker letter), and its name.
// Drawn, not a button: the controller's button is the shortcut (no cursor to move, no touch). action: 0 A .. 3 Y,
// 4 Plus (always the plate: the icon font is read for the face buttons only).
// lit: amber, the shortcut is on (Night mode). enabled false: greyed out (not taken yet).
inline void shortcut_tile(int action, const char* name, ImVec2 size, bool lit, bool enabled = true) {
    const ImGuiStyle& st = ImGui::GetStyle();
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    if (!enabled) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.35f);
    d->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y),
                     lit ? ImGui::GetColorU32(IM_COL32(204, 122, 26, 255)) : ImGui::GetColorU32(ImGuiCol_Button),
                     st.FrameRounding);
    // the button picture nearly as tall as the tile (its cell has a margin of its own)
    const float r = size.y * 0.45f;
    const ImVec2 c(p.x + st.FramePadding.x + r, p.y + size.y * 0.5f);
    if (!(enabled && action <= 3 && g_face_icon && g_face_icon(d, action, c, r))) {
        const char key[2] = {action == 4 ? '+' : "ABXY"[action & 3], 0};
        d->AddCircleFilled(c, r * 0.8f, ImGui::GetColorU32(IM_COL32(112, 112, 118, 255)));
        const ImVec2 ks = ImGui::CalcTextSize(key);
        d->AddText(ImVec2(c.x - ks.x * 0.5f, c.y - ks.y * 0.5f), ImGui::GetColorU32(IM_COL32(38, 38, 42, 255)), key);
    }
    const ImVec2 ns = ImGui::CalcTextSize(name, nullptr, true);
    const float left = c.x + r + st.ItemInnerSpacing.x, right = p.x + size.x - st.FramePadding.x;
    d->AddText(ImVec2(left + std::max(0.0f, (right - left - ns.x) * 0.5f), p.y + (size.y - ns.y) * 0.5f),
               ImGui::GetColorU32(ImGuiCol_Text), name, ImGui::FindRenderedTextEnd(name));
    if (!enabled) ImGui::PopStyleVar();
}
#endif

// The confirmation. open: Quit Game was chosen this frame. in_game: a save file is being played (then it
// says that unsaved progress is lost). controller_back: B this frame (answers Cancel, as Esc does).
// forced: a test run's answer (WWHD_TEST_QUIT_ANSWER), given once the dialog is up.
// (local, Switch) night_key / quit_key / restart_key: the Shortcuts popup's buttons, Y, Plus and A, pressed this frame.
inline Answer dialog(bool open, bool in_game, bool controller_back, Answer forced = Answer::None,
                     bool night_key = false, bool quit_key = false, bool restart_key = false) {
#ifdef __SWITCH__
    // (local) + in the menu: the Shortcuts popup. Each shortcut is a controller button, shown beside its name:
    // Y toggles Night mode (the popup stays open), A restarts the game, + quits it, B or the X closes it. Restart
    // and Quit are greyed out for the first 1.5 s the popup shows (a quick double press of + can't quit), then
    // one press does it. Nothing is selected and nothing is tapped: the buttons are the shortcuts.
    (void)in_game;
    // no dimmed screen behind this popup: the style's dim colour is cleared while it shows and put back after
    ImVec4& dim = ImGui::GetStyle().Colors[ImGuiCol_ModalWindowDimBg];
    static ImVec4 dimSaved;
    static bool dimCleared = false;
    if (!popup::begin(menu_i18n::tr("Shortcuts"), open)) {
        if (dimCleared) {
            dim = dimSaved;
            dimCleared = false;
        }
        return Answer::None;
    }
    if (!dimCleared) {
        dimSaved = dim;
        dimCleared = true;
    }
    dim.w = 0;
    static double openedAt = 0;
    if (open) {
        openedAt = ImGui::GetTime();
        night_key = quit_key = restart_key = false;  // (the press that opened it, + or A on Quit Game, is not a shortcut)
    }
    constexpr double kReady = 1.5;  // seconds Restart and Quit stay greyed out
    const bool ready = ImGui::GetTime() - openedAt >= kReady;
    auto answer = Answer::None;
    const bool night = g_night_get && g_night_get();
    if (night_key && g_night_set) g_night_set(!night);
    if (ready && restart_key) answer = Answer::Restart;
    else if (ready && quit_key) answer = Answer::Quit;
    const ImGuiStyle& st = ImGui::GetStyle();
    const ImVec2 size(ImGui::GetFontSize() * 7.5f, ImGui::GetFrameHeight() * 1.5f);
    const float row = size.x * 3 + st.ItemSpacing.x * 2;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (ImGui::GetContentRegionAvail().x - row) * 0.5f));
    // (### and what follows are not drawn)
    shortcut_tile(3, menu_i18n::tr("Night###shortcut_night"), size, g_night_get && g_night_get());  // Y
    ImGui::SameLine();
    shortcut_tile(0, menu_i18n::tr("Restart###shortcut_restart"), size, false, ready);  // A
    ImGui::SameLine();
    shortcut_tile(4, menu_i18n::tr("Quit###shortcut_quit"), size, false, ready);  // Plus
    if (popup::dismissed(controller_back)) answer = Answer::Cancel;
    if (answer == Answer::None) answer = forced;
    if (answer != Answer::None) ImGui::CloseCurrentPopup();
    popup::end();
    return answer;
#else
    (void)night_key;
    (void)quit_key;
    (void)restart_key;
    if (!popup::begin(menu_i18n::tr(quitprompt::kTitle), open)) return Answer::None;
    ImGui::PushTextWrapPos(popup::wrap_pos(26));
    if (in_game) ImGui::TextWrapped("%s", menu_i18n::tr(quitprompt::kProgressLost));
    else ImGui::TextWrapped("%s", menu_i18n::tr("The game closes."));
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    auto answer = Answer::None;
    const ImVec2 size(ImGui::GetFontSize() * 7, 0);
    // Cancel first: keyboard and controller start on it (A or Enter right away keeps playing), and so does
    // a controller after the mouse or a touch (Dear ImGui then lands on the first button, not the default)
    if (ImGui::Button(menu_i18n::tr(kCancel), size)) answer = Answer::Cancel;
    ImGui::SetItemDefaultFocus();
    ImGui::SameLine();
    if (ImGui::Button(menu_i18n::tr(kQuit), size)) answer = Answer::Quit;
    if (popup::dismissed(controller_back)) answer = Answer::Cancel;  // the X, a tap outside, Esc or B
    if (answer == Answer::None) answer = forced;
    if (answer != Answer::None) ImGui::CloseCurrentPopup();
    popup::end();
    return answer;
#endif
}
}  // namespace overlay::quit

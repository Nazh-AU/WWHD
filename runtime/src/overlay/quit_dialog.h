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
enum class Answer { None, Quit, Cancel };
constexpr const char* kButton = "Quit Game";
constexpr const char* kQuit = "Quit##quit_game";
constexpr const char* kCancel = "Cancel##quit_game";
// (local, Switch) the Shortcuts popup's Night mode button: set by overlay.cpp (this header stays free of the game)
inline bool (*g_night_get)() = nullptr;
inline void (*g_night_set)(bool on) = nullptr;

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

// The confirmation. open: Quit Game was chosen this frame. in_game: a save file is being played (then it
// says that unsaved progress is lost). controller_back: B this frame (answers Cancel, as Esc does).
// forced: a test run's answer (WWHD_TEST_QUIT_ANSWER), given once the dialog is up.
inline Answer dialog(bool open, bool in_game, bool controller_back, Answer forced = Answer::None) {
#ifdef __SWITCH__
    // (local) + in the menu: the Shortcuts popup (was the "Quit Game?" question). Night mode first, in focus, toggled
    // with one press (the popup stays open); Quit Game asks "Sure?" on the first press (the button keeps its place and
    // its focus, 3 seconds) and quits on the second. B, the X or a tap outside close it.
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
    static bool armed = false;
    static double armedAt = 0;
    if (open) armed = false;
    if (armed && ImGui::GetTime() - armedAt > 3.0) armed = false;
    auto answer = Answer::None;
    const ImGuiStyle& st = ImGui::GetStyle();
    const ImVec2 size(ImGui::GetFontSize() * 5, 0);
    const float row = size.x * 2 + st.ItemSpacing.x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (ImGui::GetContentRegionAvail().x - row) * 0.5f));
    // Night mode: "Night", amber while it is on
    const bool night = g_night_get && g_night_get();
    char label[96];
    if (night) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.80f, 0.48f, 0.10f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.90f, 0.58f, 0.18f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.95f, 0.65f, 0.25f, 1.0f));
    }
    const bool nightPressed = ImGui::Button(menu_i18n::tr("Night###shortcut_night"), size);
    if (night) ImGui::PopStyleColor(3);
    if (nightPressed && g_night_set) g_night_set(!night);
    ImGui::SetItemDefaultFocus();
    ImGui::SameLine();
    snprintf(label, sizeof label, "%s###shortcut_quit", menu_i18n::tr(armed ? "Sure?" : "Quit"));
    if (ImGui::Button(label, size)) {
        if (armed) answer = Answer::Quit;
        else {
            armed = true;
            armedAt = ImGui::GetTime();
        }
    }
    if (popup::dismissed(controller_back)) answer = Answer::Cancel;
    if (answer == Answer::None) answer = forced;
    if (answer != Answer::None) {
        armed = false;
        ImGui::CloseCurrentPopup();
    }
    popup::end();
    return answer;
#else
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

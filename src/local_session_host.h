#pragma once

#include <filesystem>

namespace rex::ui {
class IUISystem;
}  // namespace rex::ui

namespace ssf2t::local_session {

// This player's input device, sound and window mode, for this process only: nothing is written to the profile. Nothing
// in normal play, like everything below.
void ApplySettings();
// After every ApplyWindow, which follows the profile's own display mode.
void StartWindowed();

// Before anything opens a gamepad, and again for the program Play restarts into.
void ClaimController();
void ReleaseController();

// Puts the game's window beside the other player's.
void PlaceGameWindow(rex::ui::IUISystem& ui);

// Records in the profile which process uses this profile now, across Play's restart.
bool WriteProcessRecord(const std::filesystem::path& user_dir);

}  // namespace ssf2t::local_session

#pragma once

namespace ssf2t::character {

inline constexpr char kEnableAkumaSetting[] = "ssf2t_enable_akuma";
inline constexpr bool kDefaultEnableAkuma = false;
inline constexpr char kEnableAkumaLabel[] = "Enable Akuma";
inline constexpr char kEnableAkumaHelp[] =
    "Unlocks the original Akuma on Character Select without the secret input sequence.";

bool AkumaEnabled();

}  // namespace ssf2t::character

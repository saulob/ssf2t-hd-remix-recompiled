#pragma once

#include <string>
#include <vector>

#include "character/cpu_palette.h"
#include "trg/launcher.h"

namespace ssf2t::character {

// A list and not buttons: the Portuguese names do not fit side by side in the control column.
inline void CpuPaletteRow(trg::Ui& ui) {
  const std::string stored = ui.settings().Get(kCpuPaletteSetting, kDefaultCpuPalette);
  if (stored != CpuPaletteFor(stored).value) ui.settings().Set(kCpuPaletteSetting, kDefaultCpuPalette);
  std::vector<trg::Option> options;
  for (const CpuPaletteOption& option : kCpuPaletteOptions) options.push_back({option.value, option.label});
  ui.Combo(kCpuPaletteLabel, kCpuPaletteHelp, kCpuPaletteSetting, kDefaultCpuPalette, options);
}

}  // namespace ssf2t::character

#pragma once

#include <cstdint>
#include <filesystem>

struct PPCContext;

namespace ssf2t::character {

void SetRosterCellDirectories(const std::filesystem::path& packages, const std::filesystem::path& game);

// Moves the quad the guest is submitting to its place on the extended grid, while its roster pass draws one.
void PlaceRosterQuad(const PPCContext& ctx, uint8_t* base);

}  // namespace ssf2t::character

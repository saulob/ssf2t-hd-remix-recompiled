#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace ssf2t {

// A bitmap font of the game's UI: a .rf glyph table and its texture, both in flog_x360.fpg.
struct GameFont {
  struct Glyph {
    uint16_t x = 0;  // top left in the texture
    uint16_t y = 0;
    uint8_t width = 0;  // drawn size in texels
    uint8_t height = 0;
    int8_t left = 0;  // from the pen to the drawn box
    uint8_t top = 0;  // from the top of the line to the drawn box
    uint8_t advance = 0;
  };
  std::map<uint16_t, Glyph> glyphs;
  std::map<std::pair<uint16_t, uint16_t>, int16_t> kerning;
};

struct FontTexture {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgba;
};

// The .rf layout: a glyph count at 8, 16-byte glyph records from 0x90, then 6-byte kerning pairs.
std::optional<GameFont> ParseGameFont(std::span<const uint8_t> rf);

// An SG28XT03 texture of big-endian ARGB4444 texels named `name`, as RGBA8.
std::optional<FontTexture> DecodeFontTexture(std::span<const uint8_t> file, std::string_view name);

// Calls draw(glyph, pen) for each glyph of `text` that `font` has, with the pen in texels after kerning. Returns the
// width in texels.
template <typename Draw>
int WalkGameText(const GameFont& font, std::string_view text, Draw&& draw) {
  int pen = 0;
  uint16_t previous = 0;
  for (const char c : text) {
    const uint16_t code = uint8_t(c);
    const auto glyph = font.glyphs.find(code);
    if (glyph == font.glyphs.end()) continue;
    if (const auto kern = font.kerning.find({previous, code}); kern != font.kerning.end()) pen += kern->second;
    draw(glyph->second, pen);
    pen += glyph->second.advance;
    previous = code;
  }
  return pen;
}

inline int GameTextWidth(const GameFont& font, std::string_view text) {
  return WalkGameText(font, text, [](const GameFont::Glyph&, int) {});
}

// Entries are keyed by the CRC-32 of the upper-case path; empty when the entry is missing or unreadable.
std::vector<uint8_t> ReadArchiveEntry(const std::filesystem::path& archive, uint32_t key);

}  // namespace ssf2t

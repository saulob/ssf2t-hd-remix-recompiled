#include "game_font.h"

#include <cstring>
#include <fstream>

#include "updater/third_party/miniz/miniz.h"

namespace ssf2t {
namespace {

constexpr size_t kGlyphCountOffset = 8;
constexpr size_t kGlyphsOffset = 0x90;
constexpr size_t kGlyphBytes = 16;
constexpr size_t kKerningBytes = 6;

constexpr char kTextureMagic[] = "SG28XT03";
constexpr size_t kTextureNameOffset = 20;
constexpr size_t kTextureFieldsBytes = 13;

constexpr char kArchiveMagic[] = "30GF";
constexpr size_t kArchiveCountOffset = 4;
constexpr size_t kArchiveIndexOffset = 0x800;
constexpr size_t kArchiveEntryBytes = 16;

uint16_t Le16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t Le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint16_t Be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }

}  // namespace

std::optional<GameFont> ParseGameFont(std::span<const uint8_t> rf) {
  if (rf.size() < kGlyphsOffset) return std::nullopt;
  const size_t count = Le16(rf.data() + kGlyphCountOffset);
  const size_t kerning_offset = kGlyphsOffset + count * kGlyphBytes;
  if (count == 0 || kerning_offset > rf.size()) return std::nullopt;
  GameFont font;
  for (size_t i = 0; i < count; ++i) {
    // Code, x, y, first kerning pair; then advance, line height, left, top, width, height, unused, kerning pairs.
    const uint8_t* r = rf.data() + kGlyphsOffset + i * kGlyphBytes;
    const GameFont::Glyph glyph{Le16(r + 2), Le16(r + 4), r[12], r[13], int8_t(r[10]), r[11], r[8]};
    font.glyphs[Le16(r)] = glyph;
    const size_t first = Le16(r + 6);
    for (size_t k = first; k < first + r[15]; ++k) {
      const size_t at = kerning_offset + k * kKerningBytes;
      if (at + kKerningBytes > rf.size()) return std::nullopt;
      font.kerning[{Le16(rf.data() + at), Le16(rf.data() + at + 2)}] = int16_t(Le16(rf.data() + at + 4));
    }
  }
  return font;
}

std::optional<FontTexture> DecodeFontTexture(std::span<const uint8_t> file, std::string_view name) {
  if (file.size() < kTextureNameOffset || std::memcmp(file.data(), kTextureMagic, sizeof(kTextureMagic) - 1) != 0) {
    return std::nullopt;
  }
  const auto* end = static_cast<const uint8_t*>(
      std::memchr(file.data() + kTextureNameOffset, '\0', file.size() - kTextureNameOffset));
  if (!end) return std::nullopt;
  const std::string_view stored(reinterpret_cast<const char*>(file.data() + kTextureNameOffset),
                                size_t(end - file.data()) - kTextureNameOffset);
  if (!stored.ends_with(name)) return std::nullopt;
  const size_t fields = (size_t(end - file.data()) + 1 + 3) & ~size_t(3);
  if (fields + kTextureFieldsBytes > file.size()) return std::nullopt;
  FontTexture texture;
  texture.width = Be16(file.data() + fields + 4);
  texture.height = Be16(file.data() + fields + 6);
  const size_t texels = size_t(texture.width) * size_t(texture.height);
  const uint8_t* data = file.data() + fields + kTextureFieldsBytes;
  if (texels == 0 || size_t(file.data() + file.size() - data) < texels * 2) return std::nullopt;
  texture.rgba.resize(texels * 4);
  for (size_t i = 0; i < texels; ++i) {
    const uint16_t argb = Be16(data + i * 2);
    texture.rgba[i * 4 + 0] = uint8_t((argb >> 8 & 0xF) * 17);
    texture.rgba[i * 4 + 1] = uint8_t((argb >> 4 & 0xF) * 17);
    texture.rgba[i * 4 + 2] = uint8_t((argb & 0xF) * 17);
    texture.rgba[i * 4 + 3] = uint8_t((argb >> 12) * 17);
  }
  return texture;
}

std::vector<uint8_t> ReadArchiveEntry(const std::filesystem::path& archive, uint32_t key) {
  std::ifstream in(archive, std::ios::binary);
  uint8_t header[kArchiveIndexOffset];
  if (!in.read(reinterpret_cast<char*>(header), sizeof(header)) ||
      std::memcmp(header, kArchiveMagic, sizeof(kArchiveMagic) - 1) != 0) {
    return {};
  }
  const uint32_t count = Le32(header + kArchiveCountOffset);
  std::vector<uint8_t> index(size_t(count) * kArchiveEntryBytes);
  if (!in.read(reinterpret_cast<char*>(index.data()), std::streamsize(index.size()))) return {};
  for (uint32_t i = 0; i < count; ++i) {
    // Key, offset, padded stored size, length; the entries read here are zlib streams.
    const uint8_t* e = index.data() + size_t(i) * kArchiveEntryBytes;
    if (Le32(e) != key) continue;
    const uint32_t stored = Le32(e + 8);
    const uint32_t length = Le32(e + 12);
    std::vector<uint8_t> raw(stored);
    in.seekg(std::streamoff(Le32(e + 4)));
    if (!in.read(reinterpret_cast<char*>(raw.data()), std::streamsize(raw.size()))) return {};
    std::vector<uint8_t> out(length);
    mz_ulong size = length;
    if (mz_uncompress(out.data(), &size, raw.data(), stored) != MZ_OK || size != length) return {};
    return out;
  }
  return {};
}

}  // namespace ssf2t

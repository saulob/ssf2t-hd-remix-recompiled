#pragma once

// The stages' files read from the player's own game, and what a list of draws covers of a 16:9 picture. No device.

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "updater/third_party/miniz/miniz.h"

#if !defined(DEFECT)
#define DEFECT(name) false
#endif

namespace ssf2t::test {

class GameArchive {
 public:
  bool Open(const std::filesystem::path& file) {
    in_.open(file, std::ios::binary);
    const std::vector<uint8_t> head = Read(0, 8);
    if (head.size() != 8 || std::memcmp(head.data(), "30GF", 4) != 0) return false;
    const std::vector<uint8_t> index = Read(0x800, size_t(Le32(head, 4)) * 16);
    for (size_t at = 0; at + 16 <= index.size(); at += 16) {
      entries_.emplace(Le32(index, at), Entry{Le32(index, at + 4), Le32(index, at + 8), Le32(index, at + 12)});
    }
    return !entries_.empty();
  }

  std::vector<uint8_t> File(std::string path) {
    for (char& c : path) c = c == '\\' ? '/' : char(std::toupper(uint8_t(c)));
    size_t twice;
    while ((twice = path.find("//")) != std::string::npos) path.erase(twice, 1);
    const auto found = entries_.find(uint32_t(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const uint8_t*>(path.data()), path.size())));
    if (found == entries_.end() || found->second.inflated > (64u << 20)) return {};
    const std::vector<uint8_t> packed = Read(found->second.offset, found->second.size);
    std::vector<uint8_t> bytes(found->second.inflated);
    mz_ulong size = mz_ulong(bytes.size());
    if (mz_uncompress(bytes.data(), &size, packed.data(), mz_ulong(packed.size())) != MZ_OK) return {};
    bytes.resize(size);
    return bytes;
  }

 private:
  struct Entry {
    uint32_t offset, size, inflated;
  };
  static uint32_t Le32(const std::vector<uint8_t>& bytes, size_t at) {
    return uint32_t(bytes[at] | bytes[at + 1] << 8 | bytes[at + 2] << 16) | uint32_t(bytes[at + 3]) << 24;
  }
  std::vector<uint8_t> Read(uint64_t at, size_t size) {
    std::vector<uint8_t> bytes(size);
    in_.clear();
    in_.seekg(std::streamoff(at));
    in_.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(size));
    bytes.resize(size_t(std::max<std::streamsize>(in_.gcount(), 0)));
    return bytes;
  }

  std::ifstream in_;
  std::map<uint32_t, Entry> entries_;
};

struct Texel {
  uint8_t r, g, b, a;
};

struct StageTexture {
  std::string name;
  int width = 0, height = 0;
  bool mips = false;
  std::vector<Texel> texels;
};

// The game's texture file: a name, a format byte (8 is DXT1, 10 is DXT5), one with its mip levels two bytes on, the size on
// the next word, then big-endian blocks row by row.
inline bool DecodeStageTexture(const std::vector<uint8_t>& file, StageTexture& out) {
  constexpr size_t kName = 20;
  constexpr uint8_t kDxt1 = 8, kDxt5 = 10;
  if (file.size() < kName || std::memcmp(file.data(), "SG28XT03", 8) != 0) return false;
  size_t at = kName;
  while (at < file.size() && file[at] != 0) ++at;
  ++at;
  if (at + 13 > file.size()) return false;
  const uint8_t format = file[at];
  constexpr uint8_t kMipBits = 5;  // the ones that make the game create or fill smaller levels
  out.mips = (file[at + 2] & kMipBits) != 0;
  const size_t size = (at + 7) & ~size_t(3);
  out.width = file[size] << 8 | file[size + 1];
  out.height = file[size + 2] << 8 | file[size + 3];
  const size_t block_bytes = format == kDxt1 ? 8 : format == kDxt5 ? 16 : 0;
  const size_t bytes = size_t(out.width / 4) * size_t(out.height / 4) * block_bytes;
  const size_t pixels = size + 9;
  if (block_bytes == 0 || bytes == 0 || file.size() < pixels + bytes) return false;
  const uint8_t* data = file.data() + pixels;
  out.texels.assign(size_t(out.width) * size_t(out.height), {});
  for (int by = 0; by < out.height / 4; ++by) {
    for (int bx = 0; bx < out.width / 4; ++bx) {
      uint8_t block[16];
      for (size_t i = 0; i < block_bytes; ++i) block[i] = data[i ^ 1];
      data += block_bytes;
      std::array<uint8_t, 8> alpha{255, 255, 255, 255, 255, 255, 255, 255};
      uint64_t alpha_bits = 0;
      const uint8_t* colour = block;
      if (format == kDxt5) {
        const int a0 = block[0], a1 = block[1];
        alpha[0] = uint8_t(a0), alpha[1] = uint8_t(a1);
        const int steps = a0 > a1 ? 7 : 5;
        for (int i = 1; i < steps; ++i) alpha[size_t(i) + 1] = uint8_t(((steps - i) * a0 + i * a1) / steps);
        if (steps == 5) alpha[6] = 0, alpha[7] = 255;
        for (int i = 0; i < 6; ++i) alpha_bits |= uint64_t(block[2 + i]) << (8 * i);
        colour = block + 8;
      }
      const int c0 = colour[0] | colour[1] << 8, c1 = colour[2] | colour[3] << 8;
      const bool punched = format == kDxt1 && c0 <= c1;
      std::array<Texel, 4> palette{};
      for (int i = 0; i < 2; ++i) {
        const int c = i == 0 ? c0 : c1;
        palette[size_t(i)] = {uint8_t((c >> 11) * 255 / 31), uint8_t((c >> 5 & 63) * 255 / 63), uint8_t((c & 31) * 255 / 31), 255};
      }
      const auto mix = [&](int m, int n, int over) {
        const auto one = [&](uint8_t x, uint8_t y) { return uint8_t((m * x + n * y) / over); };
        return Texel{one(palette[0].r, palette[1].r), one(palette[0].g, palette[1].g), one(palette[0].b, palette[1].b), 255};
      };
      palette[2] = punched ? mix(1, 1, 2) : mix(2, 1, 3);
      palette[3] = punched ? Texel{0, 0, 0, 0} : mix(1, 2, 3);
      const uint32_t indices = uint32_t(colour[4] | colour[5] << 8 | colour[6] << 16) | uint32_t(colour[7]) << 24;
      for (int i = 0; i < 16; ++i) {
        Texel texel = palette[indices >> (2 * i) & 3];
        if (format == kDxt5) texel.a = alpha[alpha_bits >> (3 * i) & 7];
        out.texels[size_t(by * 4 + i / 4) * size_t(out.width) + size_t(bx * 4 + i % 4)] = texel;
      }
    }
  }
  return true;
}

struct PictureVertex {
  double x, y, u, v;  // x and y in the picture, from 0 to 1 and y down
  uint32_t colour;
};

struct StageDraw {
  const StageTexture* texture = nullptr;  // null is one the test does not know
  std::vector<std::array<PictureVertex, 3>> triangles;
  // What a counterproof does to the finished picture: a hole, or something over one. In the units of its vertices.
  struct Spot {
    double left, top, right, bottom;
    bool opens;
  };
  std::vector<Spot> spots;
};

struct PicturePixel {
  float r = 0, g = 0, b = 0;
  float open = 1;  // how much of the clear colour is left
};

// The columns `from` to `to` of one row a triangle covers, the texture coordinates at the first one, and how they change
// from a column to the next one and from a row to the next one.
struct StageSpan {
  int row, from, to;
  double u, v, du, dv, down_u, down_v;
};

// Covers what the device covers: the pixels whose centre lies inside, left and top edges in, right and bottom ones out.
template <typename Visit>
void ForEachSpan(const std::array<PictureVertex, 3>& t, int width, int height, int first, int last, Visit&& visit, int first_row = 0,
                 int last_row = std::numeric_limits<int>::max()) {
  std::array<double, 3> x, y;
  for (size_t i = 0; i < 3; ++i) x[i] = t[i].x * width, y[i] = t[i].y * height;
  const double area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
  if (area == 0 || !std::isfinite(area) || std::ranges::max(x) < first || std::ranges::min(x) > last) return;
  const auto along_x = [&](double a, double b, double c) { return ((b - a) * (y[2] - y[0]) - (c - a) * (y[1] - y[0])) / area; };
  const auto along_y = [&](double a, double b, double c) { return ((c - a) * (x[1] - x[0]) - (b - a) * (x[2] - x[0])) / area; };
  const double du = along_x(t[0].u, t[1].u, t[2].u), dv = along_x(t[0].v, t[1].v, t[2].v);
  const double down_u = along_y(t[0].u, t[1].u, t[2].u), down_v = along_y(t[0].v, t[1].v, t[2].v);
  const auto [low_y, high_y] = std::ranges::minmax(y);
  const int top = std::max(first_row, int(std::ceil(low_y - 0.5)));
  const int bottom = std::min({height, last_row, int(std::ceil(high_y - 0.5))});
  for (int row = top; row < bottom; ++row) {
    const double cy = row + 0.5;
    double from = std::numeric_limits<double>::infinity(), to = -from;
    for (size_t i = 0; i < 3; ++i) {
      const size_t j = (i + 1) % 3;
      if ((y[i] <= cy) == (y[j] <= cy)) continue;
      const double at = x[i] + (cy - y[i]) * (x[j] - x[i]) / (y[j] - y[i]);
      from = std::min(from, at), to = std::max(to, at);
    }
    if (!(from < to)) continue;
    const int begin = int(std::ceil(std::max(from - 0.5, double(first)))), end = int(std::ceil(std::min(to - 0.5, double(last))));
    const double right = begin + 0.5 - x[0], low = cy - y[0];
    if (begin < end) visit(StageSpan{row, begin, end, t[0].u + right * du + low * down_u, t[0].v + right * dv + low * down_v, du, dv,
                                 down_u, down_v});
  }
}

// Columns first to last of a picture, drawn the way the device draws: pixel centres, source-over blending.
struct StageCanvas {
  int width, height, first, last;
  std::vector<PicturePixel> pixels;
  bool smooth = false;  // the four nearest texels, as the device's filter; otherwise the nearest one
  std::vector<int> rows;  // the only ones it has, in order, if not all

  StageCanvas(int picture_width, int picture_height, int first_column, int last_column, std::vector<int> only_rows = {})
      : width(picture_width), height(picture_height), first(first_column), last(last_column), rows(std::move(only_rows)) {
    pixels.resize(size_t(last - first) * (rows.empty() ? size_t(height) : rows.size()));
    if (rows.empty()) return;
    place_.assign(size_t(height), -1);
    for (size_t i = 0; i < rows.size(); ++i) place_[size_t(rows[i])] = int(i);
  }

  int Place(int row) const { return place_.empty() ? row : place_[size_t(row)]; }  // of a row in `pixels`, or -1
  int RowAt(int place) const { return rows.empty() ? place : rows[size_t(place)]; }
  PicturePixel& At(int x, int y) { return pixels[size_t(Place(y)) * size_t(last - first) + size_t(x - first)]; }

  void Draw(const StageDraw& draw) {
    for (const auto& triangle : draw.triangles) {
      ForEachSpan(triangle, width, height, first, last, [&](const StageSpan& span) {
        for (int i = 0; i < span.to - span.from; ++i) {
          Blend(draw, At(span.from + i, span.row), span.u + i * span.du, span.v + i * span.dv, triangle[0].colour);
        }
      });
    }
    Damage(draw);
  }

  // Only `open` of every pixel: it does not depend on the order, so what is covered is not looked at again.
  void Cover(const StageDraw& draw, float open_enough) {
    for (const auto& triangle : draw.triangles) {
      const float alpha = float(triangle[0].colour >> 24) / 255;
      ForEachSpan(triangle, width, height, first, last, [&](const StageSpan& span) {
        if (Place(span.row) < 0) return;
        PicturePixel* pixel = &At(span.from, span.row);
        for (int i = 0; i < span.to - span.from; ++i, ++pixel) {
          if (pixel->open <= open_enough && !DEFECT(transparency_opens)) continue;
          float covers = alpha;
          if (draw.texture) {
            const std::array<float, 4> texel = Sample(*draw.texture, span.u + i * span.du, span.v + i * span.dv);
            covers *= DEFECT(black_art_opens) && texel[0] + texel[1] + texel[2] == 0 ? 0 : texel[3];
          }
          pixel->open = DEFECT(transparency_opens) ? 1 - covers : pixel->open * (1 - covers);
        }
      });
    }
    Damage(draw);
  }

 private:
  std::vector<int> place_;

  void Damage(const StageDraw& draw) {
    for (const StageDraw::Spot& spot : draw.spots) {
      const auto from = [](double at, int size) { return int(std::ceil(at * size - 0.5)); };
      for (int y = std::max(0, from(spot.top, height)); y < std::min(height, from(spot.bottom, height)); ++y) {
        if (Place(y) < 0) continue;
        for (int x = std::max(first, from(spot.left, width)); x < std::min(last, from(spot.right, width)); ++x) {
          At(x, y) = {.open = spot.opens ? 1.0f : 0.0f};
        }
      }
    }
  }

  std::array<float, 4> Sample(const StageTexture& texture, double u, double v) const {
    const auto at = [&](int x, int y) {
      const auto wrap = [](int t, int size) { return size_t((t % size + size) % size); };
      const Texel& texel = texture.texels[wrap(y, texture.height) * size_t(texture.width) + wrap(x, texture.width)];
      return std::array<float, 4>{float(texel.r) / 255, float(texel.g) / 255, float(texel.b) / 255, float(texel.a) / 255};
    };
    if (!smooth) return at(int(std::floor(u * texture.width)), int(std::floor(v * texture.height)));
    const double x = u * texture.width - 0.5, y = v * texture.height - 0.5;
    const int left = int(std::floor(x)), top = int(std::floor(y));
    const float right_part = float(x - left), low_part = float(y - top);
    const std::array<std::array<float, 4>, 4> near4{at(left, top), at(left + 1, top), at(left, top + 1), at(left + 1, top + 1)};
    std::array<float, 4> mixed{};
    for (size_t i = 0; i < 4; ++i) {
      const float up = near4[0][i] + (near4[1][i] - near4[0][i]) * right_part;
      const float low = near4[2][i] + (near4[3][i] - near4[2][i]) * right_part;
      mixed[i] = up + (low - up) * low_part;
    }
    return mixed;
  }

  void Blend(const StageDraw& draw, PicturePixel& pixel, double u, double v, uint32_t colour) {
    float a = float(colour >> 24) / 255, r = float(colour >> 16 & 255) / 255, g = float(colour >> 8 & 255) / 255, b = float(colour & 255) / 255;
    if (draw.texture) {
      const std::array<float, 4> texel = Sample(*draw.texture, u, v);
      a *= texel[3], r *= texel[0], g *= texel[1], b *= texel[2];
    }
    pixel.r += (r - pixel.r) * a, pixel.g += (g - pixel.g) * a, pixel.b += (b - pixel.b) * a, pixel.open *= 1 - a;
  }
};

}  // namespace ssf2t::test

#pragma once

// Where a picture shows none of its stage's art, and whether the original framing shows the same place of the art open.

#include <map>
#include <optional>
#include <set>
#include <span>
#include <vector>

#include "stage_picture.h"

namespace ssf2t::test {

inline constexpr float kOpenEnough = 0.05f;

struct PictureSize {
  int width, height;
};

struct Columns {
  int first, last;
};

// A pixel nothing covers: the textures that lie on it all the same, open there, and where in each of them it is.
struct OpenPixel {
  struct Texels {
    const StageTexture* texture;
    double u, v, wide, high;  // in texels; the last two are the size of the pixel
  };
  int x = 0, y = 0;
  std::vector<Texels> art;
};

// Of all the rows, or of these alone.
inline std::vector<OpenPixel> OpenPixels(std::span<const StageDraw> picture, PictureSize size, Columns range, bool smooth = false,
                                         const std::vector<int>& rows = {}) {
  const auto [first, last] = range;
  StageCanvas canvas(size.width, size.height, first, last, rows);
  canvas.smooth = smooth;
  for (const StageDraw& draw : picture) canvas.Cover(draw, kOpenEnough);
  const int columns = last - first;
  std::vector<OpenPixel> open;
  std::map<int, size_t> index;
  for (size_t i = 0; i < canvas.pixels.size(); ++i) {
    if (canvas.pixels[i].open <= kOpenEnough) continue;
    index[int(i)] = open.size();
    open.push_back({first + int(i) % columns, canvas.RowAt(int(i) / columns), {}});
  }
  if (open.empty()) return open;
  for (const StageDraw& draw : picture) {
    if (!draw.texture) continue;
    const double wide = draw.texture->width, high = draw.texture->height;
    for (const auto& triangle : draw.triangles) {
      ForEachSpan(triangle, size.width, size.height, first, last, [&](const StageSpan& span) {
        const int place = canvas.Place(span.row);
        if (place < 0) return;
        const int start = place * columns + span.from - first, end = start + span.to - span.from;
        for (auto at = index.lower_bound(start); at != index.end() && at->first < end; ++at) {
          const int i = at->first - start;
          open[at->second].art.push_back({draw.texture, (span.u + i * span.du) * wide, (span.v + i * span.dv) * high,
                                          (std::abs(span.du) + std::abs(span.down_u)) * wide, (std::abs(span.dv) + std::abs(span.down_v)) * high});
        }
      });
    }
  }
  return open;
}

// The texels the original framing shows open, apart for each set of textures that lie there on each other.
class OpenArt {
 public:
  using Parts = std::array<const StageTexture*, 2>;

  // `gap` names two parts of the art with a gap between them, whose rows are then known wherever it lies along them.
  explicit OpenArt(Parts gap = {}) : gap_(gap) {}

  void Add(const OpenPixel& pixel) {
    if (const auto rows = GapRows(pixel)) {
      GapRange& range = gap_ranges_[(*rows)[0] >= 0];
      for (const OpenPixel::Texels& art : pixel.art) {
        const double row = 1.1 * art.high;  // the next row of the picture is at the same end of the gap
        for (size_t i = 0; i < 2; ++i) {
          if (art.texture == gap_[i]) range[i][0] = std::min(range[i][0], art.v - row), range[i][1] = std::max(range[i][1], art.v + row);
        }
      }
    }
    Marks& marks = marks_[Key(pixel)];
    marks.resize(pixel.art.size());
    for (size_t i = 0; i < pixel.art.size(); ++i) {
      const OpenPixel::Texels& art = pixel.art[i];
      if (marks[i].empty()) marks[i].resize(art.texture->texels.size());
      const auto [left, right] = Reach(art.u, art.wide);
      const auto [top, bottom] = Reach(art.v, art.high);
      for (int y = top; y <= bottom; ++y) {
        for (int x = left; x <= right; ++x) marks[i][At(art.texture, x, y)] = true;
      }
    }
  }

  bool Exactly(const OpenPixel& pixel) const {
    const auto found = marks_.find(Key(pixel));
    return found != marks_.end() && Matches(pixel, *found, {}, {});
  }

  bool InGap(const OpenPixel& pixel) const {
    const auto rows = GapRows(pixel);
    if (!rows) return false;
    const bool both = (*rows)[0] >= 0;
    const GapRange& range = gap_ranges_[both];
    const auto within = [&](size_t i) { return (*rows)[i] >= range[i][0] && (*rows)[i] <= range[i][1]; };
    return within(1) && (!both || within(0));
  }

  // The layers move against each other, so the same place can be open with one layer more or less on it. One more is open
  // here as well. One less must end in open texels, where its end hides nothing, or lie outside the picture.
  bool Shows(const OpenPixel& pixel, std::span<const StageDraw> picture, PictureSize size) const {
    return std::ranges::any_of(marks_, [&](const auto& seen) { return Matches(pixel, seen, picture, size); });
  }

 private:
  using Textures = std::vector<const StageTexture*>;
  using Marks = std::vector<std::vector<bool>>;
  using GapRange = std::array<std::array<double, 2>, 2>;
  static constexpr GapRange kNoRows{{{1e9, -1e9}, {1e9, -1e9}}};

  // Where the pixel lies on the gap's lower part and, unless that has ended there, on its upper one.
  std::optional<std::array<double, 2>> GapRows(const OpenPixel& pixel) const {
    std::array<double, 2> rows{-1, -1};
    for (const OpenPixel::Texels& art : pixel.art) {
      for (size_t i = 0; i < 2; ++i) {
        if (art.texture == gap_[i]) rows[i] = art.v;
      }
    }
    return rows[1] >= 0 ? std::optional(rows) : std::nullopt;
  }

  static Textures Key(const OpenPixel& pixel) {
    Textures key;
    for (const OpenPixel::Texels& art : pixel.art) key.push_back(art.texture);
    return key;
  }
  static std::pair<int, int> Reach(double at, double wide) { return {int(std::floor(at - wide / 2)) - 1, int(std::floor(at + wide / 2)) + 1}; }
  static size_t At(const StageTexture* texture, int x, int y) {
    const auto wrap = [](int at, int size) { return size_t((at % size + size) % size); };
    return wrap(y, texture->height) * size_t(texture->width) + wrap(x, texture->width);
  }

  // A layer that covers nothing may be at any place of its own, once one behind it lets the clear colour through as Original shows it.
  static bool Matches(const OpenPixel& pixel, const std::pair<const Textures, Marks>& seen, std::span<const StageDraw> picture, PictureSize size) {
    size_t next = 0;
    int shared = 0;
    bool lets_through = false;
    for (size_t i = 0; i < seen.first.size(); ++i) {
      size_t at = next;
      while (at < pixel.art.size() && pixel.art[at].texture != seen.first[i]) ++at;
      if (at == pixel.art.size()) {
        if (!EndsOpen(pixel, seen.first[i], picture, size)) return false;
        continue;
      }
      const OpenPixel::Texels& art = pixel.art[at];
      const size_t texel = At(art.texture, int(std::floor(art.u)), int(std::floor(art.v)));
      const float alpha = float(art.texture->texels[texel].a) / 255;
      if (!seen.second[i][texel] && !(lets_through && alpha <= kOpenEnough)) return false;
      lets_through |= alpha > kOpenEnough && alpha < 1 - kOpenEnough;
      next = at + 1, ++shared;
    }
    return shared > 0;
  }

  // Whether the end of this texture's draw that is nearest to the pixel, on its row, covers nothing.
  static bool EndsOpen(const OpenPixel& pixel, const StageTexture* texture, std::span<const StageDraw> picture, PictureSize size) {
    int nearest = std::numeric_limits<int>::max();
    float alpha = 0;
    for (const StageDraw& draw : picture) {
      if (draw.texture != texture) continue;
      for (const auto& triangle : draw.triangles) {
        ForEachSpan(triangle, size.width, size.height, -4 * size.width, 5 * size.width, [&](const StageSpan& span) {
          for (const int column : {span.from, span.to - 1}) {
            if (std::abs(column - pixel.x) >= nearest) continue;
            nearest = std::abs(column - pixel.x);
            const double u = span.u + (column - span.from) * span.du, v = span.v + (column - span.from) * span.dv;
            alpha = float(texture->texels[At(texture, int(std::floor(u * texture->width)), int(std::floor(v * texture->height)))].a) / 255;
          }
        }, pixel.y, pixel.y + 1);
      }
    }
    return alpha <= kOpenEnough;
  }

  std::map<Textures, Marks> marks_;
  Parts gap_;
  std::array<GapRange, 2> gap_ranges_{kNoRows, kNoRows};  // with the lower part alone, and with both
};

// How far two layers move against each other while a side bar's width goes by, in columns of a picture of 1280.
inline constexpr double kDrift = 3;

// The open pixels of a picture that are no place the original framing shows open, nor the end of one that a nearer layer
// hides there and has moved off by this drift.
inline std::vector<OpenPixel> NewlyOpen(const std::vector<OpenPixel>& open, const OpenArt& art, std::span<const StageDraw> picture, PictureSize size) {
  std::set<std::pair<int, int>> known;
  std::vector<OpenPixel> others, found;
  for (const OpenPixel& pixel : open) {
    if (art.Exactly(pixel) || art.InGap(pixel) || art.Shows(pixel, picture, size)) {
      known.emplace(pixel.y, pixel.x);
    } else {
      others.push_back(pixel);
    }
  }
  const int drift = int(std::ceil(kDrift * size.width / 1280));
  for (OpenPixel& pixel : others) {
    const auto beside = known.lower_bound({pixel.y, pixel.x - drift});
    if (beside == known.end() || beside->first != pixel.y || beside->second > pixel.x + drift) found.push_back(std::move(pixel));
  }
  return found;
}

// What a pixel of the picture is to the player.
enum class Shown {
  kArt,
  kBlackArt,     // the art itself is black there
  kOverAnother,  // a transparent place of a layer, over one that covers it
  kAsOriginal,   // open, at a place of the art that Original shows open as well
  kNewlyOpen,    // open, but at no such place
  kNoArt,        // open, and no layer lies there
};

// `open` and `newly` are the open pixels of these columns, and those of them that Original shows nowhere.
inline std::vector<Shown> Classify(std::span<const StageDraw> picture, PictureSize size, Columns range, std::span<const OpenPixel> open,
                                   std::span<const OpenPixel> newly) {
  StageCanvas canvas(size.width, size.height, range.first, range.last);
  std::vector<bool> transparent(canvas.pixels.size());
  const auto place = [&](int x, int y) { return size_t(y) * size_t(range.last - range.first) + size_t(x - range.first); };
  for (const StageDraw& draw : picture) {
    canvas.Draw(draw);
    if (!draw.texture) continue;
    const auto wrap = [](double at, int of) { return size_t((int(std::floor(at * of)) % of + of) % of); };
    for (const auto& triangle : draw.triangles) {
      ForEachSpan(triangle, size.width, size.height, range.first, range.last, [&](const StageSpan& span) {
        for (int i = 0; i < span.to - span.from; ++i) {
          const size_t texel = wrap(span.v + i * span.dv, draw.texture->height) * size_t(draw.texture->width) +
                               wrap(span.u + i * span.du, draw.texture->width);
          if (float(draw.texture->texels[texel].a) / 255 <= kOpenEnough) transparent[place(span.from + i, span.row)] = true;
        }
      });
    }
  }
  std::vector<Shown> shown(canvas.pixels.size());
  for (size_t i = 0; i < shown.size(); ++i) {
    const PicturePixel& pixel = canvas.pixels[i];
    constexpr float kBlack = 8.0f / 255;
    shown[i] = std::max({pixel.r, pixel.g, pixel.b}) < kBlack ? Shown::kBlackArt : transparent[i] ? Shown::kOverAnother : Shown::kArt;
  }
  const auto inside = [&](const OpenPixel& pixel) { return pixel.x >= range.first && pixel.x < range.last; };
  for (const OpenPixel& pixel : open) {
    if (inside(pixel)) shown[place(pixel.x, pixel.y)] = Shown::kAsOriginal;
  }
  for (const OpenPixel& pixel : newly) {
    if (inside(pixel)) shown[place(pixel.x, pixel.y)] = pixel.art.empty() ? Shown::kNoArt : Shown::kNewlyOpen;
  }
  return shown;
}

}  // namespace ssf2t::test

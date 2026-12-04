#include "move_overlay.h"

#include <imgui.h>

#include <memory>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/immediate_drawer.h>
#include <rex/ui/keybinds.h>

#include "aspect_ratio.h"
#include "character/akuma_portrait.h"
#include "game_font.h"
#include "netplay/guest_netplay.h"
#include "presentation_setting.h"
#include "settings.h"
#include "title_update_image.h"

namespace ssf2t {
namespace {

// The HUD's player names use HelveticaBold60 at size 42 in the 1920x1080 UI space, white with a black shadow 4 units
// down and right. The move goes one line below them: P1 left aligned, P2 right aligned (InGame screen, hud group).
constexpr uint32_t kFontKey = 0xA74CB39A;         // "FONTS/HELVETICABOLD60.RF"
constexpr uint32_t kFontTextureKey = 0x79E64D83;  // "C:\RF font\HelveticaBold60-0"; the archive keeps no path for it
constexpr char kFontTextureName[] = "HelveticaBold60-0";
constexpr float kUiWidth = 1920.0f;
constexpr float kUiHeight = 1080.0f;
constexpr float kFontScale = 42.0f / 60.0f;
constexpr float kShadowOffset = 4.0f;
constexpr float kNameLeft = 376.0f;    // p1_gamertag x 386, hud x -10
constexpr float kNameRight = 1540.0f;  // p2_gamertag x 1550, hud x -10
constexpr float kMoveTop = 246.0f;     // gamertag y 175, hud y 28.8, then one line of 42

// The fight work's mode words: the second is 4 for a match, the third 10 while a round is fought. Character select,
// the VS screen and the round call run in the same fight loop with other values.
constexpr uint32_t kMatchModeOffset = 4;
constexpr uint32_t kRoundModeOffset = 8;
constexpr uint16_t kMatchMode = 4;
constexpr uint16_t kRoundFightMode = 10;

// Maps the UI space onto the game picture: letterboxed at the game's aspect ratio, or stretched to the window.
struct UiToScreen {
  float x0, y0, scale_x, scale_y;
  ImVec2 operator()(float x, float y) const { return {x0 + x * scale_x, y0 + y * scale_y}; }
};

UiToScreen HudMapping(const ImVec2& display) {
  const float aspect = float(InfoFor(ParseAspectRatio(rex::cvar::GetFlagByName("ssf2t_aspect_ratio"))).ratio);
  const character::ViewRect view =
      character::GuestView(display.x, display.y, aspect, rex::cvar::GetFlagByName(kLetterboxSetting) != "false");
  // The HUD keeps its 16:9 layout centred in wider or narrower pictures.
  const float scale_x = view.width / (kUiHeight * aspect);
  return {(display.x - kUiWidth * scale_x) * 0.5f, view.y, scale_x, view.height / kUiHeight};
}

template <typename G>
class MoveOverlay final : public rex::ui::ImGuiDialog {
 public:
  MoveOverlay(rex::ui::ImGuiDrawer* drawer, rex::ui::ImmediateDrawer* immediate_drawer,
              std::filesystem::path archive)
      : ImGuiDialog(drawer), immediate_drawer_(immediate_drawer), archive_(std::move(archive)) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    if (!REXCVAR_GET(ssf2t_show_move_overlay)) return;
    auto* kernel = REX_KERNEL_STATE();
    if (!kernel) return;
    const netplay::GuestMemory memory{kernel->memory()->virtual_membase()};
    if (memory.U32(G::kStateFunction) != G::kFightLoop) return;
    const uint32_t work = memory.U32(G::kFightWork);
    if (!netplay::PlausibleGuestPointer(work) || memory.U16(work + kMatchModeOffset) != kMatchMode ||
        memory.U16(work + kRoundModeOffset) != kRoundFightMode) {
      return;
    }
    const uint32_t block = memory.U32(G::kFighterBlockPointer);
    if (!netplay::PlausibleGuestPointer(block) || !LoadFont()) return;
    const UiToScreen map = HudMapping(io.DisplaySize);
    for (int side = 0; side < 2; ++side) {
      const FighterAction action = ReadFighterAction(memory, block + netplay::kFighterOffsets[side]);
      if (action.character < 0) continue;
      const std::string label = MoveLabel(action);
      const float width = float(GameTextWidth(*font_, label)) * kFontScale;
      const float left = side == 0 ? kNameLeft : kNameRight - width;
      DrawText(map, label, left + kShadowOffset, kMoveTop + kShadowOffset, IM_COL32(0, 0, 0, 255));
      DrawText(map, label, left, kMoveTop, IM_COL32(255, 255, 255, 255));
    }
  }

 private:
  // The font is read from the game archive on the first fight, once.
  bool LoadFont() {
    if (tried_) return texture_ != nullptr;
    tried_ = true;
    const std::vector<uint8_t> rf = ReadArchiveEntry(archive_, kFontKey);
    const std::vector<uint8_t> file = ReadArchiveEntry(archive_, kFontTextureKey);
    font_ = ParseGameFont(rf);
    const std::optional<FontTexture> texture = DecodeFontTexture(file, kFontTextureName);
    if (!font_ || !texture || !immediate_drawer_) {
      REXLOG_WARN("Move overlay: could not load {} from {}", kFontTextureName, archive_.string());
      return false;
    }
    texture_size_ = ImVec2(float(texture->width), float(texture->height));
    texture_ = immediate_drawer_->CreateTexture(uint32_t(texture->width), uint32_t(texture->height),
                                                rex::ui::ImmediateTextureFilter::kLinear, false, texture->rgba.data());
    return texture_ != nullptr;
  }

  void DrawText(const UiToScreen& map, std::string_view text, float x, float top, ImU32 colour) {
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    const ImTextureID id = reinterpret_cast<ImTextureID>(texture_.get());
    WalkGameText(*font_, text, [&](const GameFont::Glyph& g, int pen) {
      const float gx = x + float(pen + g.left) * kFontScale;
      const float gy = top + float(g.top) * kFontScale;
      list->AddImage(id, map(gx, gy), map(gx + float(g.width) * kFontScale, gy + float(g.height) * kFontScale),
                     ImVec2(float(g.x) / texture_size_.x, float(g.y) / texture_size_.y),
                     ImVec2(float(g.x + g.width) / texture_size_.x, float(g.y + g.height) / texture_size_.y), colour);
    });
  }

  rex::ui::ImmediateDrawer* immediate_drawer_;
  std::filesystem::path archive_;
  bool tried_ = false;
  std::optional<GameFont> font_;
  std::unique_ptr<rex::ui::ImmediateTexture> texture_;
  ImVec2 texture_size_;
};

}  // namespace

void CreateMoveOverlay(rex::ui::ImGuiDrawer* drawer, rex::ui::ImmediateDrawer* immediate_drawer,
                       const std::filesystem::path& game_dir, [[maybe_unused]] GuestVersion guest) {
  rex::ui::RegisterBind("bind_ssf2t_move_overlay", kMoveOverlayKey, "Toggle move overlay", [] {
    rex::cvar::SetFlagByName("ssf2t_show_move_overlay", REXCVAR_GET(ssf2t_show_move_overlay) ? "false" : "true");
  });
  const std::filesystem::path archive = game_dir / kAssetArchive;
  // Retained by the drawer for the session.
#if SSF2T_TITLE_UPDATE_IMAGE
  if (guest == GuestVersion::kTitleUpdate023) {
    new MoveOverlay<netplay::TitleUpdate023Netplay>(drawer, immediate_drawer, archive);
    return;
  }
#endif
  new MoveOverlay<netplay::Base013Netplay>(drawer, immediate_drawer, archive);
}

}  // namespace ssf2t

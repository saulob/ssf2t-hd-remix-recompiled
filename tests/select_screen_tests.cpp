// Issue #23 on a recompiled image: the game's own Character Select code (entry, tick, cursor, texts and roster pass) with
// the port's hooks, and what it submits to the graphics device captured in memory. Exits 77 without the game files.
// Run: ssf2t_select_screen_tests base013|tu023 [--defect=<name in kDefects>]

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

#include <rex/kernel/object/kernel_thread.h>
#include <rex/kernel/thread_registry.h>
#include <rex/kernel/title_paths.h>
#include <rex/platform/file.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/image.h>
#include <rex/ppc/recompiled_code.h>

#include "defect_proof.h"
#include "guest_image.h"
#include "title_runtime_support.h"

// The port's hooks, as functions a defect can leave out. The quad hook submits to the test instead of the device.
#pragma push_macro("REX_HOOK_RAW")
#undef REX_HOOK_RAW
#define REX_HOOK_RAW(name) [[maybe_unused]] static void Port_##name(PPCContext& __restrict ctx, uint8_t* base)
#define __imp__base013_sub_823F75D8 SubmitToDevice
#define __imp__tu023_sub_823F7D48 SubmitToDevice
#include "../src/character/akuma_navigation.cpp"
#include "../src/character/roster_cells_hook.cpp"
#include "../src/character/select_activity.cpp"
#include "../src/character/select_labels_hook.cpp"
#include "../src/character/ultra_cursor_hook.cpp"
#include "../src/fight_area_hook.cpp"
#undef __imp__base013_sub_823F75D8
#undef __imp__tu023_sub_823F7D48
#pragma pop_macro("REX_HOOK_RAW")

#include "character/host_rollback.h"
#include "character/ultra_fighters.h"
#include "character/versus_cpu.h"

namespace fs = std::filesystem;
namespace character = ssf2t::character;
using character::FighterIdentity;
using character::PadDirection;
using character::SecretCells;

namespace {

enum class Defect {
  kNone, kQuadsStay, kP2Stays, kPanelsLast, kAkumaAboveGrid, kExtrasBeside, kBothGrids, kCursorStays, kGuestMoves,
  kOldSideRoute, kLabelsStay, kSpritesStay, kTitleStays, kWrongFighter, kTimeUpRyu, kArcadeLeftOut, kArcadeRejected,
  kAspectInState,
};
Defect g_defect = Defect::kNone;

uint8_t g_mode = 0;
uint32_t g_checked_byte = 0, g_widescreen_flag = 0;  // for kAspectInState
uint8_t g_aspects_written = 0;  // a bit per picture whose kind the defect wrote
bool g_time_up = false;
bool g_scene = false;  // the game runs its own frames and scene, instead of the select's functions alone

bool ArcadeLeftOut() {
  return g_mode == 0 && (g_defect == Defect::kArcadeLeftOut || g_defect == Defect::kArcadeRejected);
}
bool LeavesTheGuest(Defect defect) { return g_defect == defect || ArcadeLeftOut(); }

SecretCells g_offer;

struct Quad {
  uint32_t texture = 0;
  double left = 0, top = 0, right = 0, bottom = 0;
  uint32_t colour = 0;
  uint32_t sprite = 0;  // code and palette of the game's sprite, 0 for the roster pass
};
std::vector<Quad> g_quads;
uint32_t g_bound = 0;
uint32_t g_sprite = 0;
constexpr uint32_t SpriteKey(uint16_t code, uint16_t palette) { return uint32_t(code) << 16 | palette; }

struct GuestHeap {
  uint32_t next = 0;
  uint32_t end = 0;
} g_heap;
bool g_widescreen = true;

struct Texture {
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint8_t> argb;
};
std::map<uint32_t, Texture> g_textures;  // by the address a bind gives
std::map<uint32_t, uint32_t> g_elements;  // by name hash

constexpr double kArcadeX = 1.583, kArcadeY = 2.0, kArcadeOrigin = 16.0;

// The game's projection outside a fight, on a 1280x720 picture.
double PictureX(double canvas) {
  const double visible = g_widescreen ? 640.0 / 0.7778 : 640.0;
  return (canvas + (visible - 640.0) / 2) * 1280.0 / visible;
}
double PictureY(double canvas) { return 720.0 - canvas * 1.5; }

float LoadFloat(const uint8_t* base, uint32_t address) {
  return std::bit_cast<float>(ssf2t::LoadBE32(ssf2t::GuestHost(base, address), 0));
}
void StoreFloat(uint8_t* base, uint32_t address, float value) {
  ssf2t::GuestStoreBE32(base, address, std::bit_cast<uint32_t>(value));
}

}  // namespace

REX_EXTERN(SubmitToDevice) {
  constexpr uint32_t kStride = 24;
  double left = 1e9, right = -1e9, low = 1e9, high = -1e9;
  for (uint32_t i = 0; i < ctx.r4.u32; ++i) {
    const double x = LoadFloat(base, ctx.r5.u32 + i * kStride), y = LoadFloat(base, ctx.r5.u32 + i * kStride + 4);
    left = std::min(left, x), right = std::max(right, x), low = std::min(low, y), high = std::max(high, y);
  }
  g_quads.push_back({g_bound, PictureX(left), PictureY(high), PictureX(right), PictureY(low),
                     ssf2t::LoadBE32(ssf2t::GuestHost(base, ctx.r5.u32 + 12), 0), g_sprite});
}

namespace ssf2t::character {

SecretCells SecretCellsFor(uint8_t) { return g_offer; }
bool UltraFightersEnabled() { return g_offer.evil_ryu || g_offer.violent_ken; }
VersusCpuOpponent& GlobalVersusCpu() {
  static VersusCpuOpponent opponent;
  return opponent;
}

}  // namespace ssf2t::character

namespace {

constexpr uint8_t kSagatLive = 9;
constexpr double kCentre = 640;

void DrawQuadHook(PPCContext& ctx, uint8_t* base, PPCFunc* port) {
  const double x = PictureX((LoadFloat(base, ctx.r5.u32) + LoadFloat(base, ctx.r5.u32 + 24) + LoadFloat(base, ctx.r5.u32 + 48) +
                             LoadFloat(base, ctx.r5.u32 + 72)) / 4);
  const bool stays = LeavesTheGuest(Defect::kQuadsStay) || (g_defect == Defect::kP2Stays && g_mode != 0 && x > kCentre + 1);
  (stays ? SubmitToDevice : port)(ctx, base);
}

template <typename G, typename S>
void NavigateHook(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original) {
  if (LeavesTheGuest(Defect::kGuestMoves)) return original(ctx, base);
  character::UltraNavigation& ultra = character::GlobalUltraNavigation();
  const int side = character::MovingSide<G>(base);
  if (side < 0) return port(ctx, base);
  uint8_t* live = base + S::kLive + side;
  const bool right = (base[S::kPad] & 0xF) == 1;
  // 0.4.0 had Evil Ryu in a column of his own, past Sagat.
  if (g_defect == Defect::kOldSideRoute && right && *live == kSagatLive && !ultra.OnUltraCell(side)) {
    ultra.Select(side, FighterIdentity::kEvilRyu);
    *live = character::kEvilRyuCarrierLive;
    return;
  }
  port(ctx, base);
  if (g_defect == Defect::kAspectInState && g_checked_byte) {
    const uint8_t wide = *ssf2t::GuestHost(base, g_widescreen_flag);
    *ssf2t::GuestHost(base, g_checked_byte) = wide;
    g_aspects_written |= uint8_t(1 << (wide & 1));
  }
  if (g_defect == Defect::kWrongFighter && ultra.OnViolentKen(side)) ultra.Select(side, FighterIdentity::kEvilRyu);
}

// Stands in for the game's texture constructor and file reader, which fill memory of the graphics device.
void CreateTexture(PPCContext& ctx, uint8_t* base) {
  const uint32_t bytes = ctx.r3.u32 * ctx.r4.u32 * 4;
  Texture texture{ctx.r3.u32, ctx.r4.u32, {}};
  const uint32_t wrapper = REX_RUNTIME()->GetGuestHeap().SystemHeapAlloc(0x100);
  std::memset(ssf2t::GuestHost(base, wrapper), 0, 0x100);
  ssf2t::GuestStoreBE32(base, wrapper, character::kArgbTextureWrapperSize);
  ssf2t::GuestStoreBE32(base, wrapper + character::kArgbTextureObject + character::kArgbTextureObjectBytes, bytes);
  g_textures[wrapper + character::kArgbTextureObject] = std::move(texture);
  ctx.r3.u64 = wrapper;
}

void ReadTexture(PPCContext& ctx, uint8_t* base) {
  Texture& texture = g_textures[ctx.r3.u32];
  const uint32_t stream = ssf2t::LoadBE32(ssf2t::GuestHost(base, ctx.r4.u32), 0);
  const uint8_t* pixels = ssf2t::GuestHost(base, stream + character::kArgbStreamHeader);
  texture.argb.assign(pixels, pixels + size_t(texture.width) * texture.height * 4);
}

// Draws the pass with the defect under test, which can take back or add cells.
void DrawRosterPass(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original);

void PlaceSpriteHook(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original) {
  const bool title = ctx.r3.u32 >= 546 && ctx.r3.u32 <= 553;
  const bool stays = LeavesTheGuest(Defect::kSpritesStay) || (g_defect == Defect::kTitleStays && title);
  (stays ? original : port)(ctx, base);
}

void DrawSprite(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint8_t* record = ssf2t::GuestHost(base, ctx.r3.u32);
  g_sprite = SpriteKey(ssf2t::LoadBE16(record, 8), ssf2t::LoadBE16(record, 10) & 0x1F);
  original(ctx, base);
  g_sprite = 0;
}

void LockFighterHook(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original) {
  (g_defect == Defect::kTimeUpRyu && g_time_up ? original : port)(ctx, base);
}

// Of the commands a frame queues, the scene needs the texts; the others are sounds and effects.
void RunCommand(PPCContext& ctx, uint8_t* base, uint32_t command, PPCFunc* write_text) {
  const uint16_t value = ssf2t::LoadBE16(ssf2t::GuestHost(base, command), 0);
  if (value >> 8 != 0x1C) return;
  ssf2t::StoreBE16(base, command, value & 0xFF);
  write_text(ctx, base);
}

void AllocateInScene(PPCContext& ctx) {
  const uint32_t bytes = (ctx.r3.u32 + 0xFF) & ~0xFFu;
  const bool fits = g_heap.end - g_heap.next >= bytes;
  ctx.r3.u64 = fits ? g_heap.next : 0;
  if (fits) g_heap.next += bytes;
}

void FindElement(PPCContext& ctx) {
  const auto found = g_elements.find(ctx.r4.u32);
  ctx.r3.u64 = found == g_elements.end() ? 0 : found->second;
}

}  // namespace

#define PORT_OR_ORIGINAL(name, defect) \
  REX_HOOK_RAW(name) { (LeavesTheGuest(Defect::defect) ? __imp__##name : Port_##name)(ctx, base); }
#define PORT(name) \
  REX_HOOK_RAW(name) { Port_##name(ctx, base); }
// Left out of the scene, or of everything but the scene.
#define NOT_IN_SCENE(name) \
  REX_EXTERN(__imp__##name); \
  REX_HOOK_RAW(name) { if (!g_scene) __imp__##name(ctx, base); }
#define ONLY_IN_SCENE(name) \
  REX_EXTERN(__imp__##name); \
  REX_HOOK_RAW(name) { if (g_scene) __imp__##name(ctx, base); }
#define SCENE_HOOKS(draw_sprite, allocate, command, index, write_text) \
  REX_EXTERN(__imp__##draw_sprite); \
  REX_EXTERN(__imp__##allocate); \
  REX_EXTERN(__imp__##command); \
  REX_EXTERN(write_text); \
  REX_HOOK_RAW(draw_sprite) { DrawSprite(ctx, base, __imp__##draw_sprite); } \
  REX_HOOK_RAW(allocate) { if (g_scene) AllocateInScene(ctx); else __imp__##allocate(ctx, base); } \
  REX_HOOK_RAW(command) { \
    if (g_scene) RunCommand(ctx, base, index, write_text); \
    else __imp__##command(ctx, base); \
  }

REX_HOOK_RAW(base013_sub_823F75D8) { DrawQuadHook(ctx, base, Port_base013_sub_823F75D8); }
REX_HOOK_RAW(base013_sub_82177728) {
  DrawRosterPass(ctx, base, Port_base013_sub_82177728, __imp__base013_sub_82177728);
}
REX_HOOK_RAW(base013_sub_82173158) {
  PlaceSpriteHook(ctx, base, Port_base013_sub_82173158, __imp__base013_sub_82173158);
}
REX_HOOK_RAW(base013_sub_82241B88) {
  LockFighterHook(ctx, base, Port_base013_sub_82241B88, __imp__base013_sub_82241B88);
}
PORT(base013_sub_8223DF78)
PORT(base013_sub_82240F78)
PORT(base013_sub_82240870)
PORT(base013_sub_82245310)
PORT_OR_ORIGINAL(base013_sub_82174870, kPanelsLast)
PORT_OR_ORIGINAL(base013_sub_8232DF78, kCursorStays)
PORT_OR_ORIGINAL(base013_sub_821DE5D8, kLabelsStay)
PORT_OR_ORIGINAL(base013_sub_821E28F0, kLabelsStay)
PORT_OR_ORIGINAL(base013_sub_8235AD30, kLabelsStay)
PORT_OR_ORIGINAL(base013_sub_8235AA68, kLabelsStay)
REX_HOOK_RAW(base013_sub_82243D78) {
  NavigateHook<ssf2t::netplay::Base013Netplay, character::Base013Move>(ctx, base, Port_base013_sub_82243D78,
                                                                       __imp__base013_sub_82243D78);
}
REX_HOOK_RAW(base013_sub_823F8550) { g_bound = ctx.r3.u32; }
REX_HOOK_RAW(base013_sub_823FDF88) { CreateTexture(ctx, base); }
REX_HOOK_RAW(base013_sub_823F92E0) { ReadTexture(ctx, base); }
REX_HOOK_RAW(base013_sub_824325A0) { FindElement(ctx); }
// The full version, the queue of drawn objects, and the sounds of a confirmed fighter.
REX_HOOK_RAW(base013_sub_823C9668) { ctx.r3.u64 = 1; }
ONLY_IN_SCENE(base013_sub_8237C358)
ONLY_IN_SCENE(base013_sub_82176668)
REX_HOOK_RAW(base013_sub_82380C98) {}
SCENE_HOOKS(base013_sub_8217AC00, base013_sub_8242DC08, base013_sub_82379580, 0x83CD52CE, base013_sub_821E27C8)
// The network, sounds, and the scene's background and device state.
NOT_IN_SCENE(base013_sub_823CEBB0)
NOT_IN_SCENE(base013_sub_82378C70)
NOT_IN_SCENE(base013_sub_821837B0)
NOT_IN_SCENE(base013_sub_82378598)
NOT_IN_SCENE(base013_sub_8217A088)
NOT_IN_SCENE(base013_sub_823E0E28)
NOT_IN_SCENE(base013_sub_823F7680)

REX_HOOK_RAW(tu023_sub_823F7D48) { DrawQuadHook(ctx, base, Port_tu023_sub_823F7D48); }
REX_HOOK_RAW(tu023_sub_82177748) {
  DrawRosterPass(ctx, base, Port_tu023_sub_82177748, __imp__tu023_sub_82177748);
}
REX_HOOK_RAW(tu023_sub_82173158) {
  PlaceSpriteHook(ctx, base, Port_tu023_sub_82173158, __imp__tu023_sub_82173158);
}
REX_HOOK_RAW(tu023_sub_82241BF0) {
  LockFighterHook(ctx, base, Port_tu023_sub_82241BF0, __imp__tu023_sub_82241BF0);
}
PORT(tu023_sub_8223E0A8)
PORT(tu023_sub_822410A8)
PORT(tu023_sub_822409A0)
PORT(tu023_sub_82245378)
PORT_OR_ORIGINAL(tu023_sub_82174890, kPanelsLast)
PORT_OR_ORIGINAL(tu023_sub_8232DE58, kCursorStays)
PORT_OR_ORIGINAL(tu023_sub_821DEC48, kLabelsStay)
PORT_OR_ORIGINAL(tu023_sub_821E2F60, kLabelsStay)
PORT_OR_ORIGINAL(tu023_sub_8235AE28, kLabelsStay)
PORT_OR_ORIGINAL(tu023_sub_8235AB60, kLabelsStay)
REX_HOOK_RAW(tu023_sub_82243DE0) {
  NavigateHook<ssf2t::netplay::TitleUpdate023Netplay, character::TitleUpdate023Move>(
      ctx, base, Port_tu023_sub_82243DE0, __imp__tu023_sub_82243DE0);
}
REX_HOOK_RAW(tu023_sub_823F8CC0) { g_bound = ctx.r3.u32; }
REX_HOOK_RAW(tu023_sub_823FE638) { CreateTexture(ctx, base); }
REX_HOOK_RAW(tu023_sub_823F9A50) { ReadTexture(ctx, base); }
REX_HOOK_RAW(tu023_sub_82432CD8) { FindElement(ctx); }
REX_HOOK_RAW(tu023_sub_823C9C60) { ctx.r3.u64 = 1; }
ONLY_IN_SCENE(tu023_sub_8237C428)
ONLY_IN_SCENE(tu023_sub_82176688)
REX_HOOK_RAW(tu023_sub_82380D68) {}
SCENE_HOOKS(tu023_sub_8217AC20, tu023_sub_8242E368, tu023_sub_82379650, 0x83CD57E6, tu023_sub_821E2E38)
NOT_IN_SCENE(tu023_sub_823CF190)
NOT_IN_SCENE(tu023_sub_82378D40)
NOT_IN_SCENE(tu023_sub_821837D0)
NOT_IN_SCENE(tu023_sub_82378668)
NOT_IN_SCENE(tu023_sub_8217A0A8)
NOT_IN_SCENE(tu023_sub_823E1528)
NOT_IN_SCENE(tu023_sub_823F7DF0)

REX_EXTERN(base013_sub_82246D38);
REX_EXTERN(base013_sub_823E2B00);
REX_EXTERN(base013_sub_82172A98);
REX_EXTERN(base013_sub_8237C200);
REX_EXTERN(base013_sub_82247E90);
REX_EXTERN(base013_sub_8217F0F0);
REX_EXTERN(base013_sub_82181AA8);
REX_EXTERN(tu023_sub_82246D80);
REX_EXTERN(tu023_sub_823E31D8);
REX_EXTERN(tu023_sub_82172A98);
REX_EXTERN(tu023_sub_8237C2D0);
REX_EXTERN(tu023_sub_82247ED8);
REX_EXTERN(tu023_sub_8217F110);
REX_EXTERN(tu023_sub_82181AB8);
REX_EXTERN(__imp__MmAllocatePhysicalMemoryEx);

namespace {

int g_checks = 0;
int g_failures = 0;
std::set<std::string> g_failed;

void Expect(bool ok, const std::string& what, const std::string& where) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  if (g_failed.insert(what).second) {
    std::printf("  %s %s (first at: %s)\n", g_defect == Defect::kNone ? "FAIL" : "caught", what.c_str(), where.c_str());
  }
}

constexpr char kCellsP1[] = "the cells left of the centre are drawn once, in their approved places";
constexpr char kCellsP2[] = "the cells right of the centre are drawn once, in their approved places";
constexpr char kSecretCells[] = "Akuma, Evil Ryu and Violent Ken are drawn once, in the fourth column";
constexpr char kPortraitP1[] = "player 1's large portrait and frame are drawn in the approved place";
constexpr char kPortraitP2[] = "player 2's large portrait and frame are drawn in the approved place";
constexpr char kPortraitMatches[] = "the large portrait is the fighter under the cursor";
constexpr char kNoOverlap[] = "no cell overlaps a large portrait or another cell";
constexpr char kMapFree[] = "nothing is drawn over the world map";
constexpr char kPanelsBehind[] = "the side panels are drawn once, behind the grid and the portraits";
constexpr char kCursorPlaced[] = "each player's cursor is centred on the cell the player is on";
constexpr char kMoves[] = "every pad move leads to the approved cell";
constexpr char kSidesApart[] = "a move of one player never changes the other";
constexpr char kRoute[] = "real pad moves reach every cell from the first one";
constexpr char kConfirmed[] = "the fighter that locks is the one under the cursor";
constexpr char kLabels[] = "names, player labels, prompts and highlights follow their portrait";
constexpr char kRulers[] = "the handicap rulers follow their portrait";
constexpr char kGuestScreen[] = "without a secret fighter the screen is the game's own";
constexpr char kNotJoined[] = "a player who has not joined has no portrait, cursor or name";
constexpr char kTitle[] = "the title is above the map, clear of the grid";
constexpr char kArcadeTexts[] = "each Arcade player's name, label, flag and country are in the approved place";
constexpr char kPressStart[] = "Press Start is shown on the free side, clear of the title and the portraits";
constexpr char kSpritesApart[] = "no text or flag touches the map, a cell or a large portrait";
constexpr char kReplay[] = "the same inputs select the same fighters on both peers, also after a rollback";
constexpr char kSameState[] = "a wide and a narrow picture leave the same state in what two peers compare";
constexpr char kSetup[] = "the scenario is set up";

enum Fighter : uint8_t {
  kRyu = 0, kHonda = 1, kBlanka = 2, kGuile = 3, kKen = 4, kChunLi = 5, kZangief = 6, kDhalsim = 7, kMBison = 8,
  kSagat = 9, kBalrog = 10, kVega = 11, kCammy = 12, kTHawk = 13, kFeiLong = 14, kDeeJay = 15,
  kLeftMystery = 16, kRightMystery = 17, kEvilRyu = 18, kViolentKen = 19, kAkuma = 32,
};
constexpr int kRows = 3, kColumns = 7;
constexpr uint8_t kApproved[kRows][kColumns] = {
    {kLeftMystery, kRyu, kHonda, kAkuma, kBlanka, kGuile, kRightMystery},
    {kBalrog, kKen, kChunLi, kEvilRyu, kZangief, kDhalsim, kSagat},
    {kVega, kTHawk, kFeiLong, kViolentKen, kDeeJay, kCammy, kMBison},
};
constexpr double kPitch = 78.8, kRowHeight = 96, kGridLeft = 364.2, kGridTop = 408;
constexpr double kPortraitLeft[2] = {127.7, 916.2}, kPortraitWidth = 236.4, kPortraitHeight = 288;
constexpr double kArcadePortraitLeft[2] = {167.1, 876.8}, kArcadePortraitTop = 72;
constexpr double kMapLeft = 472, kMapTop = 189, kMapRight = 841, kMapBottom = 360;
constexpr double kMovedPixels = 39.4;

constexpr PadDirection kDirections[] = {PadDirection::kUp, PadDirection::kDown, PadDirection::kLeft,
                                        PadDirection::kRight};
constexpr uint16_t PadBit(PadDirection direction) {
  switch (direction) {
    case PadDirection::kUp: return 8;
    case PadDirection::kDown: return 4;
    case PadDirection::kLeft: return 2;
    case PadDirection::kRight: return 1;
  }
  return 0;
}
constexpr uint16_t kPunch = 0x10, kKick = 0x100;

bool Offered(uint8_t id) {
  if (id == kAkuma) return g_offer.akuma;
  if (id == kEvilRyu) return g_offer.evil_ryu;
  return id != kViolentKen || g_offer.violent_ken;
}

std::pair<int, int> Place(uint8_t id) {
  for (int row = 0; row < kRows; ++row) {
    for (int column = 0; column < kColumns; ++column) {
      if (kApproved[row][column] == id) return {row, column};
    }
  }
  return {-1, -1};
}

uint8_t Neighbour(uint8_t from, PadDirection direction) {
  auto [row, column] = Place(from);
  do {
    if (direction == PadDirection::kUp) row = (row + kRows - 1) % kRows;
    if (direction == PadDirection::kDown) row = (row + 1) % kRows;
    if (direction == PadDirection::kLeft) column = (column + kColumns - 1) % kColumns;
    if (direction == PadDirection::kRight) column = (column + 1) % kColumns;
  } while (!Offered(kApproved[row][column]));
  return kApproved[row][column];
}

// With the Akuma option off, the game's own hidden way to him still works: Up from E. Honda, in Arcade from Guile.
// Classic Arcade has none, and online only an agreed Akuma can be chosen.
bool GuestRoute(uint8_t mode, uint8_t style, uint8_t from, PadDirection direction) {
  if (g_offer.akuma || mode == 3 || direction != PadDirection::kUp) return false;
  return mode == 0 ? style != 0 && from == kGuile : from == kHonda;
}

struct Build {
  const char* name;
  ssf2t::GuestVersion guest;
  PPCFunc *enter, *tick, *cursor, *roster, *panels, *write_name, *write_label, *place_prompt, *place_highlight;
  PPCFunc *guest_roster, *guest_panels;
  uint32_t data_end, block, text, text_copy, object, live, akuma_mark, style, mode, grid_layout, large, widescreen, ui;
  uint32_t vertex_at, vertex_end, panel_edges, panels_texture, mini, large_table, frame, mystery_cell, prompts, strings;
  uint32_t string_index, text_source, text_cursor, text_place;
  // The game's own frames and scene.
  PPCFunc *boot, *write_text, *add_art, *run_objects, *run_select, *list_sprites, *draw_scene;
  uint32_t boot_buffer, stage_table, sprites, sprite_source, versus, device, frame_count;
};

const Build kBase013{
    "base013", ssf2t::GuestVersion::kBase013, base013_sub_8223DF78, base013_sub_82246D38, base013_sub_8232DF78,
    base013_sub_82177728, base013_sub_82174870, base013_sub_821DE5D8, base013_sub_821E28F0, base013_sub_8235AD30,
    base013_sub_8235AA68, __imp__base013_sub_82177728, __imp__base013_sub_82174870,
    0x84BD2B98, 0x83E09CC0, 0x83E09CC4, 0x83E09D6C, 0x83CD52D8, 0x83CA6C9C, 0x83C133A8, 0x83A3876D, 0x83CA294F,
    0x83CA290E, 0x83A21374, 0x83C1A828, 0x847FAF4C, 0x83E3D8FC, 0x83E3D8F8, 0x83BE951C, 0x83BE5AB4, 0x83BE59E8,
    0x83BE59A0, 0x83BE32D4, 0x83BE599C, 0x83BE58F0, 0x83B3DA24, 0x83CD52CE, 0x83CD52EC, 0x83CD52F0, 0x83CD52B8,
    base013_sub_823E2B00, base013_sub_821E27C8, base013_sub_82172A98, base013_sub_8237C200, base013_sub_82247E90,
    base013_sub_8217F0F0, base013_sub_82181AA8, 0x83E37CC8, 0x83B41C78, 0x83BE84F8, 0x83E09E78, 0x83CA6C74, 0x83C1A820, 0x83E37F78};
const Build kTitleUpdate023{
    "tu023", ssf2t::GuestVersion::kTitleUpdate023, tu023_sub_8223E0A8, tu023_sub_82246D80, tu023_sub_8232DE58,
    tu023_sub_82177748, tu023_sub_82174890, tu023_sub_821DEC48, tu023_sub_821E2F60, tu023_sub_8235AE28,
    tu023_sub_8235AB60, __imp__tu023_sub_82177748, __imp__tu023_sub_82174890,
    0x84BD30B8, 0x83E0A1D8, 0x83E0A1DC, 0x83E0A284, 0x83CD57F0, 0x83CA71B4, 0x83C13428, 0x83A387E5, 0x83CA2E67,
    0x83CA2E26, 0x83A21374, 0x83C1A8A8, 0x847FB46C, 0x83E3DE1C, 0x83E3DE18, 0x83BE959C, 0x83BE5B34, 0x83BE5A68,
    0x83BE5A20, 0x83BE3354, 0x83BE5A1C, 0x83BE5970, 0x83B3DAA4, 0x83CD57E6, 0x83CD5804, 0x83CD5808, 0x83CD57D0,
    tu023_sub_823E31D8, tu023_sub_821E2E38, tu023_sub_82172A98, tu023_sub_8237C2D0, tu023_sub_82247ED8,
    tu023_sub_8217F110, tu023_sub_82181AB8, 0x83E381E0, 0x83B41CF8, 0x83BE8578, 0x83E0A390, 0x83CA718C, 0x83C1A8A0, 0x83E38490};

constexpr uint32_t kDataStart = 0x83A20000;
constexpr uint32_t kArenaBytes = 0x60000;
constexpr uint32_t kSceneBytes = 0x1000000;
constexpr uint32_t kFighterBlock[2] = {0x700, 0xB00};
constexpr uint32_t kSide = 897, kSelecting = 898, kLocked = 899, kPad = 912, kCharacter = 925, kHidden = 961;
constexpr uint32_t kSidesInPlay = 930;
constexpr uint32_t kJoined = 1168, kPromptOption = 1286, kTimeUp = 23654, kPromptOpen = 137;
constexpr uint32_t kSpriteText = 4016;
constexpr int kLockTicks = 95;
constexpr int kOpeningFrames = 45;  // the pads are ignored before
constexpr uint8_t kArcade = 0, kLocalMatch = 1, kTraining = 2, kOnline = 3;
constexpr uint8_t kClassic = 0, kRemix = 1;

enum class Art { kUnknown, kMini, kLarge, kFrame, kMystery, kPanel, kPrompt, kAkumaCell, kEvilRyuCell, kViolentKenCell,
                 kClosedCell, kNamePlate };

// The high definition art of the sprites the test looks at, as the game's textures/replacements.tsv has it.
struct SpriteArt {
  uint16_t code, palette;
  int16_t x, y;
  uint16_t width, height;
};
constexpr uint16_t kTitleCode = 0x488, kPressStartCode = 0x138, kLabelCode[2] = {0x240, 0x242};
constexpr uint16_t kRyuName = 0x700, kKenName = 0x740, kJapanFlag = 0x3290, kUsaFlag = 0x328C, kJapan = 0x322C, kUsa = 0x3294;
constexpr uint16_t kCursorCode[2] = {0x3361, 0x335A}, kCursorPalettes[2] = {26, 10};
constexpr SpriteArt kSpriteArt[] = {
    {kTitleCode, 13, -15, 0, 170, 20},  {kPressStartCode, 0, 0, 0, 112, 16}, {kLabelCode[0], 13, 0, 0, 32, 16},
    {kLabelCode[1], 13, 0, 2, 32, 16},  {kRyuName, 13, -4, -1, 96, 16},      {kKenName, 13, -1, -1, 96, 16},
    {kJapanFlag, 29, 0, 0, 32, 16},     {kUsaFlag, 29, 0, 0, 32, 16},        {kJapan, 14, 0, 0, 48, 8},
    {kUsa, 14, 0, 0, 32, 8},            {kCursorCode[0], 26, -16, -20, 32, 48}, {kCursorCode[0], 10, -16, -20, 32, 48},
    {kCursorCode[1], 26, -16, -36, 32, 48}, {kCursorCode[1], 10, -16, -36, 32, 48},
};

struct Screen;
const Screen* g_screen = nullptr;

struct Screen {
  const Build& build;
  PPCContext& ctx;
  uint8_t* base;
  uint32_t arena = 0;
  uint32_t scene_arena = 0;
  uint32_t cursor_object = 0;
  uint8_t joined = 3;
  uint32_t used = 0;
  uint32_t block = 0;
  std::vector<uint8_t> loaded{};  // the image's data as the game loads it
  std::map<uint32_t, std::pair<Art, int>> art{};
  std::vector<std::vector<uint8_t>> cell_art{};

  uint8_t* At(uint32_t address) const { return ssf2t::GuestHost(base, address); }
  uint8_t Byte(uint32_t address) const { return *At(address); }
  uint16_t Half(uint32_t address) const { return ssf2t::LoadBE16(At(address), 0); }
  uint32_t Word(uint32_t address) const { return ssf2t::LoadBE32(At(address), 0); }
  void Byte(uint32_t address, uint8_t value) const { *At(address) = value; }
  void Half(uint32_t address, uint16_t value) const { ssf2t::StoreBE16(At(address), 0, value); }
  void Word(uint32_t address, uint32_t value) const { ssf2t::StoreBE32(At(address), 0, value); }

  uint32_t Call(PPCFunc* function, std::initializer_list<uint32_t> args = {}) const {
    const PPCContext saved = ctx;
    ctx.r1.u32 -= 0x200;
    PPCRegister* registers[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8};
    size_t index = 0;
    for (const uint32_t arg : args) registers[index++]->u64 = arg;
    ctx.lr = 0;
    function(ctx, base);
    const uint32_t result = ctx.r3.u32;
    ctx = saved;
    return result;
  }

  uint32_t Alloc(uint32_t bytes) {
    const uint32_t address = arena + used;
    used += (bytes + 0xFF) & ~0xFFu;
    return address;
  }

  bool Prepare(const fs::path& packages, const fs::path& game) {
    arena = Call(__imp__MmAllocatePhysicalMemoryEx, {0, kArenaBytes, 4, 0, 0xFFFFFFFF, 0});
    scene_arena = Call(__imp__MmAllocatePhysicalMemoryEx, {0, kSceneBytes, 4, 0, 0xFFFFFFFF, 0});
    if (arena == 0 || scene_arena == 0) return false;
    g_screen = this;
    loaded.assign(base + kDataStart, base + build.data_end);
    character::SetRosterCellDirectories(packages, game);
    const character::PortraitImage frame = character::LoadAkumaPortrait(game / "flog_x360.fpg");
    if (frame.error) return false;
    cell_art.push_back(character::ToGuestCellImage(frame).argb);
    for (const character::UltraPortrait which : {character::UltraPortrait::kEvilRyu, character::UltraPortrait::kViolentKen}) {
      character::PortraitImage image = character::LoadUltraPortrait(packages / character::kUltraPortraitFile, which);
      if (image.error) return false;
      character::ApplyRosterFrame(image, frame);
      cell_art.push_back(character::ToGuestCellImage(image).argb);
    }
    return true;
  }

  void Slot(uint32_t slot, Art kind, int index = 0) {
    const uint32_t object = Alloc(0x100);
    Word(slot, object);
    art[object + character::kArgbTextureObject] = {kind, index};
  }

  // The game as it is loaded, with nothing left of an earlier start.
  void Load(uint8_t mode, const SecretCells& offer) {
    std::memcpy(base + kDataStart, loaded.data(), loaded.size());
    std::memset(At(arena), 0, kArenaBytes);
    used = 0;
    art.clear();
    g_elements.clear();
    g_offer = offer;
    g_mode = mode;
    g_widescreen = true;
    g_scene = g_time_up = false;
    character::ResetHostSelect(character::GlobalUltraNavigation(), character::GlobalHostMoves());
  }

  void SetMode(uint8_t mode, uint8_t style) {
    const uint32_t ui = Alloc(0x400);
    Word(build.ui, ui);
    Word(ui + 136, Alloc(0x100));
    for (const char* ruler : {"p1_handicap", "p2_handicap"}) g_elements[character::ElementHash(ruler)] = Alloc(0x100);
    for (uint32_t side = 0; side < 2; ++side) Byte(Player(side) + kSide, uint8_t(side));
    Byte(build.mode, mode);
    Byte(build.style, style);
    Byte(build.widescreen, 1);
    cursor_object = Alloc(0x100);
    for (int id = 0; id < 17; ++id) {
      Slot(build.mini + uint32_t(id) * 4, Art::kMini, id);
      Slot(build.large_table + uint32_t(id) * 4, Art::kLarge, id);
    }
    Slot(build.mystery_cell, Art::kMystery);
    Slot(build.frame, Art::kFrame);
    Slot(build.panels_texture, Art::kPanel, 0);
    Slot(build.panels_texture + 4, Art::kPanel, 1);
    for (uint32_t i = 0; i < 8; ++i) Slot(build.prompts + i * 4, Art::kPrompt, int(i));
    const float edges[] = {16.0f, 0.0f, 624.0f, 480.0f};
    for (uint32_t i = 0; i < 4; ++i) StoreFloat(base, build.panel_edges + i * 4, edges[i]);
  }

  // The functions of Character Select alone, just entered.
  void Start(uint8_t mode, uint8_t style, const SecretCells& offer, uint8_t players = 3) {
    Load(mode, offer);
    block = Alloc(0x10000);
    Word(build.block, block);
    Word(build.object + 4, block);
    Word(build.text, Alloc(0x4000));
    Word(build.text_copy, Alloc(0x4000));
    SetMode(mode, style);
    Byte(build.grid_layout, mode != kArcade);
    Word(ssf2t::kHdBackground, ssf2t::kCharacterSelectBackground);
    Enter(players);
    Tick(0, 0);
  }

  // Its data initializers fill the table the stage loader reads.
  void RequireBoot() const {
    const uint32_t stages = Word(build.stage_table);
    for (uint32_t i = 0; i < 32; ++i) {
      if (Word(stages + i * 4) != 0) return;
    }
    std::printf("FAIL %s: the game's boot left its stage table empty\n", build.name);
    std::_Exit(1);
  }

  // The game's own start and frames, up to a Character Select that takes the pads.
  void OpenScene(uint8_t mode, uint8_t style, const SecretCells& offer, uint8_t players) {
    Load(mode, offer);
    std::memset(At(scene_arena), 0, kSceneBytes);
    g_heap = {scene_arena, scene_arena + kSceneBytes};
    g_scene = true;
    joined = players;
    Word(build.boot_buffer, 1);  // already allocated
    Call(build.boot);
    RequireBoot();
    block = Word(build.block);
    Word(build.object + 4, block);
    Word(build.sprites, Word(build.sprite_source));
    SetMode(mode, style);
    Byte(build.versus, mode != kArcade);
    Byte(block + kJoined, players);
    Byte(block + kSidesInPlay, players);
    for (uint32_t side = 0; side < 2; ++side) Byte(Player(side) + kSelecting, players >> side & 1);
    const uint32_t texture = Alloc(0x100);
    for (uint32_t i = 0; i < 4; ++i) Half(texture + i * 2, 32);
    for (const SpriteArt& sprite : kSpriteArt) {
      const uint32_t record = Alloc(0x20);
      const uint16_t fields[] = {sprite.code,  sprite.palette, uint16_t(sprite.x), uint16_t(sprite.y),
                                 sprite.width, sprite.height,  0};
      for (uint32_t i = 0; i < std::size(fields); ++i) Half(record + 8 + i * 2, fields[i]);
      Word(record + 24, texture);
      Call(build.add_art, {record});
    }
    Word(build.device, 1);
    Frames(kOpeningFrames);
  }

  void Frames(int count, uint16_t p1 = 0, uint16_t p2 = 0) const {
    for (int i = 0; i < count; ++i) {
      Word(build.frame_count, Word(build.frame_count) + 1);
      Half(Player(0) + kPad, p1);
      Half(Player(1) + kPad, p2);
      Call(build.run_objects);
      Call(build.run_select);
    }
  }
  void Press(int side, uint16_t pad) const {
    Frames(1, side == 0 ? pad : 0, side == 0 ? 0 : pad);
    Frames(1);
  }

  void ResetVertices() const {
    const uint32_t vertices = arena + kArenaBytes - 0x10000;
    Word(build.vertex_at, vertices);
    Word(build.vertex_end, vertices + 0x10000);
  }

  std::vector<Quad> DrawScene() const {
    g_quads.clear();
    ResetVertices();
    Word(build.frame_count, Word(build.frame_count) + 1);
    Call(build.list_sprites);
    Call(build.draw_scene);
    return g_quads;
  }

  void Enter(uint8_t players) {
    joined = players;
    Byte(block + kJoined, joined);
    for (uint32_t side = 0; side < 2; ++side) {
      if (joined >> side & 1) Byte(Player(side) + kSelecting, 1);
    }
    Call(build.enter);
  }

  uint32_t Player(uint32_t side) const { return block + kFighterBlock[side]; }

  void Tick(uint16_t p1, uint16_t p2) const {
    for (uint32_t side = 0; side < 2; ++side) {
      if ((joined >> side & 1) == 0) continue;
      Word(build.object + 8, Player(side));
      Half(Player(side) + kPad, side == 0 ? p1 : p2);
      Call(build.tick);
    }
    for (uint32_t side = 0; side < 2; ++side) {
      if (joined >> side & 1) PlaceCursor(side);
    }
  }

  // The game's cursor also takes a player off a cell, so it runs in every tick.
  void PlaceCursor(uint32_t side) const {
    const uint32_t previous = Word(build.object);
    std::memset(At(cursor_object), 0, 0x100);
    Word(build.object, cursor_object);
    Byte(cursor_object + 33, uint8_t(side));
    Call(build.cursor);
    Word(build.object, previous);
  }
  void TickSide(int side, uint16_t pad) const { Tick(side == 0 ? pad : 0, side == 0 ? 0 : pad); }

  uint8_t On(int side) const {
    if (character::GlobalUltraNavigation().OnEvilRyu(side)) return kEvilRyu;
    if (character::GlobalUltraNavigation().OnViolentKen(side)) return kViolentKen;
    return Byte(build.live + uint32_t(side));
  }

  void Put(int side, uint8_t id) const {
    const bool evil = id == kEvilRyu, violent = id == kViolentKen;
    character::GlobalUltraNavigation().Select(
        side, evil ? FighterIdentity::kEvilRyu : violent ? FighterIdentity::kViolentKen : FighterIdentity::kGuest);
    Byte(build.live + uint32_t(side), evil ? kRyu : violent ? kKen : id);
    Byte(build.akuma_mark + uint32_t(side), id == kAkuma);
  }

  // Onto a cell by a real move from beside it, so the portrait changes as it does for a player.
  void MoveOnto(int side, uint8_t id) const {
    const uint8_t right = Neighbour(id, PadDirection::kRight), left = Neighbour(id, PadDirection::kLeft);
    const bool from_right = right != kRightMystery && right != kLeftMystery;
    Put(side, from_right ? right : left);
    TickSide(side, 0);
    TickSide(side, PadBit(from_right ? PadDirection::kLeft : PadDirection::kRight));
  }

  std::pair<Art, int> ArtOf(const Quad& quad) const {
    if (const auto known = art.find(quad.texture); known != art.end()) return known->second;
    const auto made = g_textures.find(quad.texture);
    if (made == g_textures.end()) return {Art::kUnknown, 0};
    for (size_t i = 0; i < cell_art.size(); ++i) {
      if (made->second.argb == cell_art[i]) return {Art(int(Art::kAkumaCell) + int(i)), 0};
    }
    return {made->second.width == made->second.height ? Art::kClosedCell : Art::kNamePlate, 0};
  }

  // One pass of the scene over the grid, as the game orders it.
  std::vector<Quad> Draw(bool hooked = true) const {
    g_quads.clear();
    ResetVertices();
    Call(hooked ? build.roster : build.guest_roster);
    Call(hooked ? build.panels : build.guest_panels);
    return g_quads;
  }

  std::string Where(const std::string& what) const {
    return std::string(build.name) + ", mode " + std::to_string(Byte(build.mode)) + ", " +
           (Byte(build.style) ? "Remix" : "Classic") + ", offer " + std::to_string(g_offer.akuma) +
           std::to_string(g_offer.evil_ryu) + std::to_string(g_offer.violent_ken) + ", " + what;
  }
};

// Where 0.4.0 and the first 7x3 grid had Arcade's secret fighters.
constexpr double kOldAkumaLeft = 600.6, kOldAkumaTop = 312, kOldUltraLeft = 955.1, kOldUltraTop[2] = {504, 600};

void DrawRosterPass(PPCContext& ctx, uint8_t* base, PPCFunc* port, PPCFunc* original) {
  if (g_defect == Defect::kArcadeLeftOut && ArcadeLeftOut()) return original(ctx, base);
  const PPCContext entry = ctx;
  port(ctx, base);
  const auto kind = [](const Quad& quad) { return g_screen->ArtOf(quad).first; };
  const auto place = [](Quad quad, double left, double top) {
    return Quad{quad.texture, left, top, left + kPitch, top + kRowHeight, quad.colour};
  };
  std::vector<Quad> old_cells;
  for (const Quad& quad : g_quads) {
    const Art art = kind(quad);
    if (art == Art::kAkumaCell) old_cells.push_back(place(quad, kOldAkumaLeft, kOldAkumaTop));
    if (art == Art::kEvilRyuCell) old_cells.push_back(place(quad, kOldUltraLeft, kOldUltraTop[0]));
    if (art == Art::kViolentKenCell) old_cells.push_back(place(quad, kOldUltraLeft, kOldUltraTop[1]));
  }
  if (g_defect == Defect::kAkumaAboveGrid) {
    std::erase_if(old_cells, [&](const Quad& quad) { return kind(quad) != Art::kAkumaCell; });
    g_quads.insert(g_quads.end(), old_cells.begin(), old_cells.end());
  }
  if (g_defect == Defect::kExtrasBeside) {
    std::erase_if(old_cells, [&](const Quad& quad) { return kind(quad) == Art::kAkumaCell; });
    std::erase_if(g_quads, [&](const Quad& quad) {
      return kind(quad) == Art::kEvilRyuCell || kind(quad) == Art::kViolentKenCell;
    });
    g_quads.insert(g_quads.end(), old_cells.begin(), old_cells.end());
  }
  if (g_defect == Defect::kBothGrids) {
    ctx = entry;
    original(ctx, base);
  }
  if (g_defect == Defect::kArcadeRejected && ArcadeLeftOut()) {
    std::erase_if(g_quads, [&](const Quad& quad) { return kind(quad) != Art::kPanel; });
    ctx = entry;
    original(ctx, base);
    g_quads.insert(g_quads.end(), old_cells.begin(), old_cells.end());
  }
}

bool Near(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }
bool Overlaps(const Quad& a, const Quad& b) {
  constexpr double kTouch = 1;
  return a.left < b.right - kTouch && b.left < a.right - kTouch && a.top < b.bottom - kTouch && b.top < a.bottom - kTouch;
}
bool SamePlace(const Quad& a, const Quad& b) {
  return Near(a.left, b.left, 0.1) && Near(a.right, b.right, 0.1) && Near(a.top, b.top, 0.1) &&
         Near(a.bottom, b.bottom, 0.1);
}
bool InCell(const Quad& quad, uint8_t id) {
  const auto [row, column] = Place(id);
  return Near(quad.left, kGridLeft + column * kPitch, 1) && Near(quad.right, kGridLeft + (column + 1) * kPitch, 1) &&
         Near(quad.top, kGridTop + row * kRowHeight, 1) && Near(quad.bottom, kGridTop + (row + 1) * kRowHeight, 1);
}

constexpr Quad kMap{0, kMapLeft, kMapTop, kMapRight, kMapBottom};

void CheckGrid(const Screen& screen, const std::vector<Quad>& quads, const std::string& what) {
  const std::string where = screen.Where(what);
  const bool arcade = screen.Byte(screen.build.mode) == kArcade;
  std::map<uint8_t, std::vector<Quad>> cells;
  std::vector<Quad> portraits[2];
  int portrait_ids[2] = {-1, -1};
  int frames[2] = {0, 0};
  int panels = 0;
  bool panels_first = true;
  std::vector<Quad> mysteries;
  for (size_t i = 0; i < quads.size(); ++i) {
    const Quad& quad = quads[i];
    if (quad.sprite != 0) continue;
    const auto [kind, index] = screen.ArtOf(quad);
    const int side = quad.left + quad.right < 2 * kCentre ? 0 : 1;
    if (kind == Art::kPanel) {
      ++panels;
      panels_first = panels_first && i < 2;
      continue;
    }
    if (kind == Art::kNamePlate) continue;
    Expect(kind != Art::kUnknown, kMapFree, where);
    const bool portrait = kind == Art::kLarge || kind == Art::kFrame;
    Expect((portrait || quad.top >= kGridTop - 1) && !Overlaps(quad, kMap), kMapFree, where);
    if (kind == Art::kMini) cells[index == 16 ? uint8_t(kAkuma) : uint8_t(index)].push_back(quad);
    if (kind == Art::kAkumaCell) cells[kAkuma].push_back(quad);
    if (kind == Art::kEvilRyuCell) cells[kEvilRyu].push_back(quad);
    if (kind == Art::kViolentKenCell) cells[kViolentKen].push_back(quad);
    if (kind == Art::kClosedCell) {
      for (const uint8_t id : {uint8_t(kAkuma), uint8_t(kEvilRyu), uint8_t(kViolentKen)}) {
        if (InCell(quad, id)) cells[id].push_back(quad);
      }
      Expect(InCell(quad, kAkuma) || InCell(quad, kEvilRyu) || InCell(quad, kViolentKen), kSecretCells, where);
    }
    if (kind == Art::kMystery) mysteries.push_back(quad);
    if (kind == Art::kLarge) {
      portraits[side].push_back(quad);
      portrait_ids[side] = index;
      Expect(i + 1 < quads.size() && screen.ArtOf(quads[i + 1]).first == Art::kFrame && SamePlace(quad, quads[i + 1]),
             side == 0 ? kPortraitP1 : kPortraitP2, where);
    }
    if (kind == Art::kFrame) ++frames[side];
  }
  std::sort(mysteries.begin(), mysteries.end(), [](const Quad& a, const Quad& b) { return a.left < b.left; });
  Expect(mysteries.size() == 2, kCellsP1, where);
  if (mysteries.size() == 2) {
    cells[kLeftMystery].push_back(mysteries[0]);
    cells[kRightMystery].push_back(mysteries[1]);
  }
  Expect(panels == 2 && panels_first, kPanelsBehind, where);

  std::vector<Quad> all;
  for (int row = 0; row < kRows; ++row) {
    for (int column = 0; column < kColumns; ++column) {
      const uint8_t id = kApproved[row][column];
      const std::vector<Quad>& drawn = cells[id];
      Expect(drawn.size() == 1 && InCell(drawn[0], id),
             column == 3 ? kSecretCells : column < 3 ? kCellsP1 : kCellsP2, where + ", cell " + std::to_string(id));
      all.insert(all.end(), drawn.begin(), drawn.end());
    }
  }
  for (int side = 0; side < 2; ++side) {
    const char* check = side == 0 ? kPortraitP1 : kPortraitP2;
    if ((screen.joined >> side & 1) == 0) {
      Expect(portraits[side].empty() && frames[side] == 0, kNotJoined, where);
      continue;
    }
    const double left = arcade ? kArcadePortraitLeft[side] : kPortraitLeft[side];
    const double top = arcade ? kArcadePortraitTop : kGridTop;
    const uint8_t on = screen.On(side);
    const bool mystery = on == kLeftMystery || on == kRightMystery;
    // The game shows the last fighter there, or none at first.
    Expect(portraits[side].size() == size_t(frames[side]) && (frames[side] == 1 || (mystery && frames[side] == 0)),
           check, where);
    for (const Quad& portrait : portraits[side]) {
      Expect(Near(portrait.left, left, 1.5) && Near(portrait.right - portrait.left, kPortraitWidth, 1) &&
                 Near(portrait.top, top, 1) &&
                 Near(portrait.bottom - portrait.top, kPortraitHeight, 1),
             check, where);
      for (const Quad& cell : all) Expect(!Overlaps(cell, portrait), kNoOverlap, where);
    }
    if (mystery) continue;
    const int shown = on == kAkuma ? 16 : on == kEvilRyu ? int(kRyu) : on == kViolentKen ? int(kKen) : on;
    Expect(portrait_ids[side] == shown, kPortraitMatches, where + ", side " + std::to_string(side));
  }
  for (size_t i = 0; i < all.size(); ++i) {
    for (size_t j = i + 1; j < all.size(); ++j) Expect(!Overlaps(all[i], all[j]), kNoOverlap, where);
  }
}

void CheckScene(const Screen& screen, const std::string& what) { CheckGrid(screen, screen.Draw(), what); }

void CheckCursors(const Screen& screen, const std::string& what) {
  for (int side = 0; side < 2; ++side) {
    if ((screen.joined >> side & 1) == 0) continue;
    screen.PlaceCursor(uint32_t(side));
    const double x = PictureX(int16_t(screen.Half(screen.cursor_object + 8)) * kArcadeX + kArcadeOrigin);
    const double y = PictureY(int16_t(screen.Half(screen.cursor_object + 12)) * kArcadeY + kArcadeOrigin);
    const auto [row, column] = Place(screen.On(side));
    Expect(Near(x, kGridLeft + (column + 0.5) * kPitch, 1.5) && Near(y, kGridTop + (row + 0.5) * kRowHeight, 1),
           kCursorPlaced, screen.Where(what + ", side " + std::to_string(side)));
  }
}

constexpr SecretCells kEveryone = {true, true, true};
constexpr SecretCells Offer(int bits) { return {(bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0}; }

template <typename Visit>
void ForEachCell(Visit&& visit) {
  for (const auto& row : kApproved) {
    for (const uint8_t id : row) {
      if (Offered(id)) visit(id);
    }
  }
}

void TestScenes(Screen& screen) {
  std::printf("the drawn screen, on every cell, both players\n");
  for (const uint8_t mode : {kArcade, kLocalMatch, kTraining, kOnline}) {
    for (const uint8_t style : {kRemix, kClassic}) {
      screen.Start(mode, style, kEveryone);
      ForEachCell([&](uint8_t id) {
        for (const uint8_t other : {id, uint8_t(kBlanka), uint8_t(kAkuma), uint8_t(kEvilRyu), uint8_t(kViolentKen)}) {
          screen.MoveOnto(0, id);
          screen.MoveOnto(1, other);
          const std::string what = "cells " + std::to_string(id) + " and " + std::to_string(other);
          Expect(screen.On(0) == id && screen.On(1) == other, kMoves, screen.Where(what));
          CheckScene(screen, what);
          CheckCursors(screen, what);
        }
      });
    }
  }
}

void TestOffers(Screen& screen) {
  std::printf("every offer of secret fighters\n");
  for (const uint8_t mode : {kArcade, kLocalMatch}) {
    for (int bits = 1; bits < 8; ++bits) {
      screen.Start(mode, kRemix, Offer(bits));
      screen.MoveOnto(0, kChunLi);
      screen.MoveOnto(1, kDeeJay);
      CheckScene(screen, "partial offer");
      CheckCursors(screen, "partial offer");
    }
  }
}

void TestMovesIn(Screen& screen, uint8_t mode) {
  for (int bits = 1; bits < 8; ++bits) {
    for (const uint8_t style : {kRemix, kClassic}) {
      screen.Start(mode, style, Offer(bits));
      for (int side = 0; side < 2; ++side) {
        ForEachCell([&](uint8_t from) {
          for (const PadDirection direction : kDirections) {
            if (GuestRoute(mode, style, from, direction)) continue;
            screen.Put(side, from);
            screen.Put(1 - side, from);
            screen.TickSide(side, PadBit(direction));
            const std::string where = screen.Where("from " + std::to_string(from) + ", side " + std::to_string(side));
            Expect(screen.On(side) == Neighbour(from, direction), kMoves, where);
            Expect(screen.On(1 - side) == from, kSidesApart, where);
          }
        });
      }

      // A player who only presses the pad: along each row, then down.
      for (int side = 0; side < 2; ++side) {
        std::set<uint8_t> visited;
        screen.Put(side, kLeftMystery);
        for (int row = 0; row < kRows; ++row) {
          for (int step = 0; step < kColumns; ++step) {
            visited.insert(screen.On(side));
            screen.TickSide(side, PadBit(PadDirection::kRight));
          }
          for (int step = 0; step < kColumns && screen.On(side) != kApproved[row][0]; ++step) {
            screen.TickSide(side, PadBit(PadDirection::kRight));
          }
          screen.TickSide(side, PadBit(PadDirection::kDown));
        }
        bool every = true;
        ForEachCell([&](uint8_t id) { every = every && visited.contains(id); });
        Expect(every && std::ranges::all_of(visited, Offered), kRoute, screen.Where("side " + std::to_string(side)));
      }
    }
  }

  const uint8_t gate = mode == kArcade ? kGuile : kHonda;
  screen.Start(mode, kRemix, {false, true, true});
  screen.Put(0, gate);
  screen.TickSide(0, PadBit(PadDirection::kUp));
  Expect(screen.On(0) == kAkuma, kMoves, screen.Where("the game's own route"));
  screen.MoveOnto(1, kDeeJay);
  CheckScene(screen, "the game's own route");
  screen.TickSide(0, PadBit(PadDirection::kDown));
  Expect(screen.On(0) == gate, kMoves, screen.Where("the game's own way back"));
}

void TestMoves(Screen& screen) {
  std::printf("every pad move of both players\n");
  for (const uint8_t mode : {kArcade, kLocalMatch}) TestMovesIn(screen, mode);
}

// The fighter the fight starts with, by the guest's fighter and the identity the port asks for.
uint8_t Locked(const Screen& screen, int side) {
  const uint32_t player = screen.Player(uint32_t(side));
  if (screen.Byte(player + kLocked) == 0) return 0xFF;
  if (screen.Byte(player + kHidden) != 0) return kAkuma;
  const uint8_t id = screen.Byte(player + kCharacter);
  const FighterIdentity identity =
      character::ResolveFighterIdentity(id, false, true, character::RequestedIdentity(side)).identity;
  if (identity == FighterIdentity::kEvilRyu) return kEvilRyu;
  return identity == FighterIdentity::kViolentKen ? uint8_t(kViolentKen) : id;
}

void WaitForLock(const Screen& screen) {
  for (int tick = 0; tick < kLockTicks; ++tick) screen.Tick(0, 0);
}

void TimeUp(const Screen& screen) {
  g_time_up = true;
  screen.Byte(screen.block + kTimeUp, 1);
  screen.Tick(0, 0);
  screen.Byte(screen.block + kTimeUp, 0);
  g_time_up = false;
  WaitForLock(screen);
}

bool LocksAs(uint8_t locked, uint8_t id) {
  return id == kLeftMystery || id == kRightMystery ? locked < 16 : locked == id;
}

void TestConfirm(Screen& screen) {
  std::printf("confirming every fighter: one player, both players, and the end of the time\n");
  g_offer = kEveryone;
  for (const uint8_t mode : {kArcade, kLocalMatch, kTraining}) {
    for (const uint8_t style : {kRemix, kClassic}) {
      ForEachCell([&](uint8_t id) {
        const uint8_t other = Neighbour(Neighbour(id, PadDirection::kDown), PadDirection::kRight);
        const std::string what = "fighters " + std::to_string(id) + " and " + std::to_string(other);
        for (const uint16_t button : {kPunch, kKick}) {
          for (int first = 0; first < 2; ++first) {
            screen.Start(mode, style, kEveryone);
            screen.MoveOnto(first, id);
            screen.TickSide(first, button);
            Expect(screen.On(1 - first) == kRyu || screen.On(1 - first) == kKen, kSidesApart, screen.Where(what));
            screen.MoveOnto(1 - first, other);
            Expect(screen.On(first) == id, kSidesApart, screen.Where(what));
            screen.TickSide(1 - first, button);
            WaitForLock(screen);
            Expect(LocksAs(Locked(screen, first), id), kConfirmed, screen.Where(what));
            Expect(LocksAs(Locked(screen, 1 - first), other), kConfirmed, screen.Where(what));
          }
        }

        screen.Start(mode, style, kEveryone);
        screen.MoveOnto(0, id);
        screen.MoveOnto(1, id);
        screen.Tick(kPunch, kPunch);
        WaitForLock(screen);
        Expect(LocksAs(Locked(screen, 0), id) && LocksAs(Locked(screen, 1), id), kConfirmed,
               screen.Where(what + ", mirrored"));

        screen.Start(mode, style, kEveryone);
        screen.MoveOnto(0, id);
        screen.MoveOnto(1, kGuile);
        TimeUp(screen);
        Expect(LocksAs(Locked(screen, 0), id) && Locked(screen, 1) == kGuile, kConfirmed,
               screen.Where(what + ", time up"));
        if (mode != kArcade) return;

        for (const bool in_time : {true, false}) {
          screen.Start(mode, style, kEveryone, 1);
          screen.MoveOnto(0, id);
          if (in_time) {
            screen.TickSide(0, kPunch);
            WaitForLock(screen);
          } else {
            TimeUp(screen);
          }
          Expect(LocksAs(Locked(screen, 0), id), kConfirmed,
                 screen.Where("fighter " + std::to_string(id) + (in_time ? ", alone" : ", alone, time up")));
        }
      });
    }
  }

  std::printf("changing fighters, and entering again\n");
  screen.Start(kLocalMatch, kRemix, kEveryone);
  screen.MoveOnto(0, kEvilRyu);
  for (const PadDirection direction : {PadDirection::kDown, PadDirection::kRight, PadDirection::kUp}) {
    screen.TickSide(0, PadBit(direction));
  }
  screen.TickSide(0, kPunch);
  WaitForLock(screen);
  Expect(Locked(screen, 0) == kZangief, kConfirmed, screen.Where("after leaving Evil Ryu and Violent Ken"));
  for (const SecretCells& offer : {kEveryone, SecretCells{}, kEveryone}) {
    screen.Start(kLocalMatch, kRemix, offer);
    Expect(!character::GlobalUltraNavigation().OnUltraCell(0) && Locked(screen, 0) == 0xFF, kConfirmed,
           screen.Where("a new select starts from nothing"));
    if (!offer.any()) continue;
    screen.MoveOnto(0, kViolentKen);
    screen.MoveOnto(1, kAkuma);
    CheckScene(screen, "a new select");
  }
}

void TestLateJoin(Screen& screen) {
  std::printf("a second player joining Arcade\n");
  screen.Start(kArcade, kRemix, kEveryone, 1);
  screen.MoveOnto(0, kEvilRyu);
  CheckScene(screen, "player 1 alone");
  screen.TickSide(0, kPunch);
  WaitForLock(screen);
  Expect(Locked(screen, 0) == kEvilRyu, kConfirmed, screen.Where("Arcade, player 1"));
  std::this_thread::sleep_for(std::chrono::milliseconds(character::kSelectSessionGapMilliseconds + 200));
  screen.Enter(2);
  screen.Tick(0, 0);
  Expect(character::GlobalUltraNavigation().OnEvilRyu(0) && !character::GlobalUltraNavigation().OnUltraCell(1),
         kSidesApart, screen.Where("the defender keeps Evil Ryu"));
  screen.MoveOnto(1, kViolentKen);
  screen.TickSide(1, kPunch);
  WaitForLock(screen);
  Expect(Locked(screen, 1) == kViolentKen && character::GlobalUltraNavigation().OnEvilRyu(0), kConfirmed,
         screen.Where("the challenger takes Violent Ken"));
}

bool At(const Quad& quad, const Quad& place) {
  return Near(quad.left, place.left, 1.5) && Near(quad.top, place.top, 1) && Near(quad.right, place.right, 1.5) &&
         Near(quad.bottom, place.bottom, 1);
}

constexpr Quad kTitlePlace{0, 445.4, 24, 864, 84};
constexpr Quad kGuestTitlePlace{0, 445.4, 444, 864, 504};
constexpr Quad kTimer{0, 600, 88, 690, 135};
constexpr Quad kPressStartPlace[2] = {{0, 127.7, 24, 403.5, 72}, {0, 876.3, 24, 1152.1, 72}};
constexpr Quad kLabelPlace[2] = {{0, 206.5, 408, 285.3, 456}, {0, 994.5, 414, 1073.3, 462}};
constexpr Quad kFlagPlace[2] = {{0, 206.5, 456, 285.3, 504}, {0, 994.5, 456, 1073.3, 504}};
constexpr double kNameTop = 360, kCountryTop = 504, kColumnLeft[2] = {167, 876}, kColumnRight[2] = {443.5, 1152.6};
constexpr double kCursorAboveCell = 12, kCursorHeight = 144;

// Every sprite of Arcade's screen: the texts, flags and cursors the game itself wrote, as the scene draws them.
void CheckArcadeSprites(const Screen& screen, const std::vector<Quad>& quads, const std::string& what) {
  const std::string where = screen.Where(what);
  const auto drawn = [&](uint16_t code, int side) {
    std::vector<Quad> found;
    for (const Quad& quad : quads) {
      const int at = quad.left + quad.right < 2 * kCentre ? 0 : 1;
      if (quad.sprite >> 16 == code && (side < 0 || at == side)) found.push_back(quad);
    }
    return found;
  };
  const auto once = [](const std::vector<Quad>& found, const Quad& place) {
    return found.size() == 1 && At(found[0], place);
  };
  const auto in_column = [](const std::vector<Quad>& found, int side, double top) {
    return found.size() == 1 && Near(found[0].top, top, 1) && found[0].left >= kColumnLeft[side] &&
           found[0].right <= kColumnRight[side];
  };

  const std::vector<Quad> title = drawn(kTitleCode, -1);
  Expect(once(title, kTitlePlace) && !Overlaps(title[0], kTimer), kTitle, where);
  for (int side = 0; side < 2; ++side) {
    const bool plays = (screen.joined >> side & 1) != 0;
    const std::vector<Quad> press_start = drawn(kPressStartCode, side);
    Expect(plays ? press_start.empty() : once(press_start, kPressStartPlace[side]), kPressStart, where);
    const std::vector<Quad> label = drawn(kLabelCode[side], -1), cursor = drawn(kCursorCode[side], -1);
    if (!plays) {
      Expect(label.empty() && cursor.empty() && drawn(kRyuName, side).empty() && drawn(kKenName, side).empty(),
             kNotJoined, where);
      continue;
    }
    const uint8_t on = screen.On(side);
    const auto [row, column] = Place(on);
    const double left = kGridLeft + column * kPitch, top = kGridTop + row * kRowHeight - kCursorAboveCell;
    Expect(once(cursor, {0, left, top, left + kPitch, top + kCursorHeight}), kCursorPlaced, where);
    Expect(once(label, kLabelPlace[side]), kArcadeTexts, where);
    if (on != kRyu && on != kKen) continue;
    Expect(once(drawn(on == kRyu ? kJapanFlag : kUsaFlag, side), kFlagPlace[side]) &&
               in_column(drawn(on == kRyu ? kJapan : kUsa, side), side, kCountryTop) &&
               in_column(drawn(on == kRyu ? kRyuName : kKenName, side), side, kNameTop),
           kArcadeTexts, where);
  }
  for (const Quad& sprite : quads) {
    const uint32_t code = sprite.sprite >> 16;
    if (code == 0 || code == kCursorCode[0] || code == kCursorCode[1]) continue;
    Expect(sprite.left >= 0 && sprite.right <= 1280 && sprite.top >= 0 && sprite.bottom <= 720, kSpritesApart, where);
    Expect(!Overlaps(sprite, kMap), kSpritesApart, where);
    for (const Quad& other : quads) {
      const Art kind = screen.ArtOf(other).first;
      if (other.sprite == 0 && kind != Art::kPanel && kind != Art::kNamePlate) {
        Expect(!Overlaps(sprite, other), kSpritesApart, where);
      }
    }
  }
}

void ShowPressStart(const Screen& screen) {
  if (screen.joined == 3) return;
  screen.Half(screen.build.string_index, screen.joined == 1 ? 5 : 4);
  screen.Call(screen.build.write_text);
}

void CheckArcade(const Screen& screen, const std::string& what) {
  const uint32_t title = screen.Word(screen.build.sprites) + 546 * 8;
  const uint32_t before = screen.Word(title);
  ShowPressStart(screen);
  const std::vector<Quad> quads = screen.DrawScene();
  CheckGrid(screen, quads, what);
  CheckArcadeSprites(screen, quads, what);
  Expect(screen.Word(title) == before, kReplay, screen.Where("the layout is not left in the game's memory"));
}

// Issue #23 as reported: Arcade, one player on Ryu, player 2's Press Start, 16:9, every fighter available.
void TestArcadeScene(Screen& screen) {
  std::printf("the whole Arcade screen, from the game's own start, frames and scene\n");
  for (const uint8_t players : {1, 2, 3}) {
    for (const uint8_t style : {kRemix, kClassic}) {
      screen.OpenScene(kArcade, style, kEveryone, players);
      const int side = players == 2 ? 1 : 0;
      const std::string who = "scene, players " + std::to_string(players);
      Expect(screen.On(side) == (players == 2 ? kKen : kRyu), kSetup, screen.Where(who));
      CheckArcade(screen, who);

      uint8_t on = screen.On(side);
      for (const PadDirection direction :
           {PadDirection::kRight, PadDirection::kRight, PadDirection::kDown, PadDirection::kDown, PadDirection::kDown,
            PadDirection::kLeft, PadDirection::kUp, PadDirection::kLeft, PadDirection::kLeft, PadDirection::kUp}) {
        on = Neighbour(on, direction);
        screen.Press(side, PadBit(direction));
        Expect(screen.On(side) == on, kMoves, screen.Where(who + ", to " + std::to_string(on)));
        CheckArcade(screen, who + ", moved to " + std::to_string(on));
      }
      ForEachCell([&](uint8_t id) {
        screen.Put(side, id);
        screen.Frames(2);
        CheckArcade(screen, who + ", on " + std::to_string(id));
      });

      screen.Put(side, kRyu);
      screen.Enter(players);
      screen.Frames(kOpeningFrames);
      CheckArcade(screen, who + ", entered again");
    }
  }

  screen.OpenScene(kArcade, kRemix, {}, 1);
  const std::vector<Quad> quads = screen.DrawScene();
  const auto title = std::ranges::find(quads, SpriteKey(kTitleCode, 13), &Quad::sprite);
  Expect(title != quads.end() && At(*title, kGuestTitlePlace), kGuestScreen, screen.Where("scene, the title"));
}

void TestVersusScenes(Screen& screen) {
  std::printf("the whole screen of the local modes\n");
  for (const uint8_t mode : {kLocalMatch, kTraining}) {
    for (const uint8_t style : {kRemix, kClassic}) {
      screen.OpenScene(mode, style, kEveryone, 3);
      ForEachCell([&](uint8_t id) {
        screen.Put(0, id);
        screen.Put(1, id);
        screen.Frames(1);
        const std::vector<Quad> quads = screen.DrawScene();
        CheckGrid(screen, quads, "scene, on " + std::to_string(id));
        const auto title = std::ranges::find(quads, SpriteKey(kTitleCode, 13), &Quad::sprite);
        Expect(title != quads.end() && At(*title, kTitlePlace), kTitle, screen.Where("scene"));
      });
    }
  }
}

void TestTexts(Screen& screen) {
  std::printf("names, player labels, prompts and handicap rulers\n");
  const auto check = [&](uint8_t mode, const SecretCells& offer, bool widescreen, int expected) {
    screen.Start(mode, kRemix, offer);
    screen.Byte(screen.build.widescreen, widescreen);
    const Build& build = screen.build;
    const uint32_t text = screen.Word(build.text), copy = screen.Word(build.text_copy);
    for (int side = 0; side < 2; ++side) {
      const int shift = side == 0 ? -expected : expected;
      const std::string where = screen.Where("side " + std::to_string(side));

      const uint32_t name = screen.Alloc(0x40);
      const uint16_t tiles[] = {13, 0x700, 0x701, 0x702, 0};
      for (uint32_t i = 0; i < std::size(tiles); ++i) screen.Half(name + i * 2, tiles[i]);
      const uint32_t at = text + (side == 0 ? 4464 : 4624);
      constexpr uint32_t kNameAt = 0x00A00050;
      screen.Word(build.text_source, name);
      screen.Word(build.text_cursor, at);
      screen.Word(build.text_place, kNameAt);
      screen.Call(build.write_name);
      const int first = int(screen.Half(at));
      for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t sprite = at + i * 8, twin = copy + (sprite - (text + kSpriteText));
        Expect(screen.Half(sprite + 4) == tiles[i + 1] && int(screen.Half(sprite)) == first + int(i) * 16 &&
                   screen.Word(sprite) == screen.Word(twin),
               kLabels, where + ", name");
      }
      // The game puts its text 16 units before the place it is given.
      Expect(first == 0x90 + shift, kLabels, where + ", name");

      const uint32_t strings = screen.Alloc(0x200);
      constexpr uint16_t kText = 0x100;
      const uint16_t index = uint16_t(23 + side), line = uint16_t(0x80 * (side + 1));
      screen.Word(build.strings, strings);
      screen.Half(strings + uint32_t(index + (mode == kArcade ? 0 : 18)) * 2, kText);
      const uint16_t label[] = {line, 0x50, 0x40, 13, 0x31, 0x50, 0};
      for (uint32_t i = 0; i < std::size(label); ++i) screen.Half(strings + kText + i * 2, label[i]);
      screen.Half(build.string_index, index);
      screen.Call(build.write_label);
      const uint32_t sprite = text + kSpriteText + line;
      Expect(screen.Half(sprite + 4) == 0x31 && int(screen.Half(sprite)) == 0x90 + shift &&
                 screen.Word(sprite) == screen.Word(copy + line),
             kLabels, where + ", player label");

      const uint32_t object = screen.Alloc(0x100);
      screen.Word(build.object, object);
      screen.Byte(object + 70, uint8_t(side));
      screen.Call(build.place_prompt);
      Expect(int16_t(screen.Half(object + 8)) == (side == 0 ? 48 : 336) + shift, kLabels, where + ", prompt");

      const int options[2][2] = {{16, 48}, {304, 336}};
      screen.Half(object + 128, 0xFFFF);
      screen.Byte(screen.Player(uint32_t(side)) + kPromptOpen, 1);
      for (uint16_t option = 0; option < 2; ++option) {
        screen.Half(screen.block + kPromptOption, option);
        for (int repeat = 0; repeat < 2; ++repeat) {
          screen.Word(build.text_source, screen.Player(uint32_t(side)));
          screen.Call(build.place_highlight);
          Expect(int16_t(screen.Half(object + 8)) == options[side][option] + shift, kLabels, where + ", highlight");
        }
      }

      screen.Draw();
      const uint32_t ruler = g_elements[character::ElementHash(side == 0 ? "p1_handicap" : "p2_handicap")];
      const double moved = expected == 0 ? 0 : (side == 0 ? -1 : 1) * kMovedPixels * 1.5;
      Expect(Near(LoadFloat(screen.base, ruler + 128), moved, 0.2), kRulers, where);
    }
  };
  check(kLocalMatch, kEveryone, true, 16);
  check(kTraining, {true, false, false}, true, 16);
  check(kOnline, kEveryone, true, 16);
  check(kLocalMatch, kEveryone, false, 0);
  check(kLocalMatch, {}, true, 0);
}

std::vector<Quad> GuestQuads(const Screen& screen, std::vector<Quad> quads) {
  std::erase_if(quads, [&](const Quad& quad) {
    const Art kind = screen.ArtOf(quad).first;
    return kind >= Art::kAkumaCell || kind == Art::kUnknown;
  });
  return quads;
}

void TestTheGuestsOwnScreens(Screen& screen) {
  std::printf("every mode without a secret fighter\n");
  const auto same = [&](const char* check, size_t added, const std::string& what) {
    const std::vector<Quad> drawn = screen.Draw();
    const std::vector<Quad> hooked = GuestQuads(screen, drawn);
    const std::vector<Quad> guest = screen.Draw(false);
    Expect(drawn.size() == hooked.size() + added, check, screen.Where(what));
    Expect(guest.size() > 18 && std::ranges::equal(hooked, guest, [](const Quad& a, const Quad& b) {
             return a.texture == b.texture && a.colour == b.colour && SamePlace(a, b);
           }),
           check, screen.Where(what));
  };
  for (const uint8_t mode : {kArcade, kLocalMatch, kTraining, kOnline}) {
    screen.Start(mode, kRemix, {});
    screen.TickSide(0, PadBit(PadDirection::kRight));
    screen.TickSide(1, PadBit(PadDirection::kRight));
    Expect(screen.On(0) == kHonda && screen.On(1) == kHonda, kGuestScreen, screen.Where("first moves"));
    same(kGuestScreen, 0, "drawing");
    screen.Put(0, kHonda);
    screen.TickSide(0, PadBit(PadDirection::kRight));
    Expect(screen.On(0) == kBlanka, kGuestScreen, screen.Where("Honda's right neighbour"));
  }
}

void TestNarrowPicture(Screen& screen, uint8_t mode) {
  std::printf("the 5:4 picture, mode %d\n", mode);
  screen.Start(mode, kRemix, kEveryone);
  screen.MoveOnto(0, kChunLi);
  screen.MoveOnto(1, kDeeJay);
  screen.Byte(screen.build.widescreen, 0);
  g_widescreen = false;
  double left = 1280, right = 0;
  std::vector<Quad> large, cells;
  for (const Quad& quad : screen.Draw()) {
    const Art kind = screen.ArtOf(quad).first;
    if (kind == Art::kPanel || kind == Art::kFrame || kind == Art::kNamePlate) continue;
    (kind == Art::kLarge ? large : cells).push_back(quad);
    left = std::min(left, quad.left);
    right = std::max(right, quad.right);
  }
  Expect(left >= 0 && right <= 1280 && Near(left, 1280 - right, 2), kNoOverlap, screen.Where("5:4 margins"));
  Expect(cells.size() == 21 && large.size() == 2, kNoOverlap, screen.Where("5:4 cells"));
  for (const Quad& cell : cells) {
    for (const Quad& portrait : large) Expect(!Overlaps(cell, portrait), kNoOverlap, screen.Where("5:4"));
  }
  g_widescreen = true;
}

struct Step {
  uint16_t p1;
  uint16_t p2;
};
constexpr Step kMatch[] = {{1, 1}, {1, 0}, {4, 4}, {0, 1}, {4, 2}, {2, 8}, {1, 1}, {8, 0}, {0, 4}, {4, 1}, {kPunch, 0},
                           {0, 8}, {0, kPunch}};
using Trace = std::vector<std::array<uint8_t, 6>>;

std::array<uint8_t, 6> Selection(const Screen& screen) {
  return {screen.On(0), screen.On(1), screen.Byte(screen.Player(0) + kCharacter), screen.Byte(screen.Player(1) + kCharacter),
          uint8_t(character::RequestedIdentity(0)), uint8_t(character::RequestedIdentity(1))};
}

void TestOnline(Screen& screen) {
  std::printf("the online select: two peers and a rollback\n");
  const auto play = [&](bool rollback) {
    Trace trace;
    screen.Start(kOnline, kRemix, kEveryone);
    for (const Step& step : kMatch) {
      if (rollback) {
        // The guest's memory and the port's own state, as the netcode saves them, then a wrong prediction undone.
        const std::vector<uint8_t> data(screen.base + kDataStart, screen.base + screen.build.data_end);
        const std::vector<uint8_t> heap(screen.At(screen.arena), screen.At(screen.arena) + kArenaBytes);
        std::array<uint8_t, character::kHostRollbackBytes> host;
        character::SaveHostRollback(character::GlobalUltraNavigation(), character::GlobalHostMoves(), host.data());
        for (const uint16_t wrong : {8, 2, 4}) screen.Tick(wrong, uint16_t(wrong == 2 ? 1 : 2));
        std::memcpy(screen.base + kDataStart, data.data(), data.size());
        std::memcpy(screen.At(screen.arena), heap.data(), heap.size());
        character::LoadHostRollback(character::GlobalUltraNavigation(), character::GlobalHostMoves(), host.data());
      }
      screen.Tick(step.p1, step.p2);
      trace.push_back(Selection(screen));
    }
    WaitForLock(screen);
    trace.push_back(Selection(screen));
    trace.push_back({Locked(screen, 0), Locked(screen, 1)});
    return trace;
  };
  const Trace host = play(false);
  screen.Put(0, kViolentKen);
  screen.Put(1, kEvilRyu);
  Expect(host == play(false), kReplay, screen.Where("a peer that came from another match"));
  Expect(host == play(true), kReplay, screen.Where("a peer that rolled back every frame"));

  screen.Start(kOnline, kRemix, kEveryone);
  std::array<uint8_t, 2> expected = {screen.On(0), screen.On(1)};
  for (const Step& step : kMatch) {
    for (size_t side = 0; side < 2; ++side) {
      const uint16_t pad = side == 0 ? step.p1 : step.p2;
      for (const PadDirection direction : kDirections) {
        if (pad == PadBit(direction)) expected[side] = Neighbour(expected[side], direction);
      }
    }
  }
  Expect(host.back()[0] == expected[0] && host.back()[1] == expected[1], kReplay, screen.Where("the locked fighters"));
}

struct PictureWalk {
  int frames = 0, differ = 0;
  int differ_in_the_byte = 0;  // the one kAspectInState writes
};

// Each frame is played twice from the same memory, once for each picture, and the bytes the rollback compares are read.
PictureWalk WalkOnlinePictures(Screen& screen) {
  constexpr uint32_t kCompared[][2] = {{0, 1638}, {1792, 3328}};
  constexpr size_t kLastCompared = kCompared[0][1] - kCompared[0][0] + kCompared[1][1] - kCompared[1][0] - 1;
  screen.Start(kOnline, kRemix, kEveryone);
  g_checked_byte = screen.block + kCompared[1][1] - 1;
  g_widescreen_flag = screen.build.widescreen;
  PictureWalk walk;
  const auto play = [&](uint16_t p1, uint16_t p2) {
    const std::vector<uint8_t> data(screen.base + kDataStart, screen.base + screen.build.data_end);
    const std::vector<uint8_t> heap(screen.At(screen.arena), screen.At(screen.arena) + kArenaBytes);
    std::array<uint8_t, character::kHostRollbackBytes> host;
    character::SaveHostRollback(character::GlobalUltraNavigation(), character::GlobalHostMoves(), host.data());
    std::array<std::vector<uint8_t>, 2> seen;
    for (const uint8_t wide : {0, 1}) {
      std::memcpy(screen.base + kDataStart, data.data(), data.size());
      std::memcpy(screen.At(screen.arena), heap.data(), heap.size());
      character::LoadHostRollback(character::GlobalUltraNavigation(), character::GlobalHostMoves(), host.data());
      screen.Byte(screen.build.widescreen, wide);
      screen.Tick(p1, p2);
      for (const auto& [from, to] : kCompared) seen[wide].insert(seen[wide].end(), screen.At(screen.block + from), screen.At(screen.block + to));
      const std::array<uint8_t, 6> selection = Selection(screen);
      seen[wide].insert(seen[wide].end(), selection.begin(), selection.end());
      std::array<uint8_t, character::kHostRollbackBytes> after;
      character::SaveHostRollback(character::GlobalUltraNavigation(), character::GlobalHostMoves(), after.data());
      seen[wide].insert(seen[wide].end(), after.begin(), after.end());
    }
    walk.differ += seen[0] != seen[1];
    walk.differ_in_the_byte += seen[0][kLastCompared] != seen[1][kLastCompared];
    Expect(seen[0] == seen[1], kSameState, screen.Where("frame " + std::to_string(walk.frames++)));
  };
  for (const Step& step : kMatch) play(step.p1, step.p2);
  for (int i = 0; i < kLockTicks; ++i) play(0, 0);
  Expect(Locked(screen, 0) && Locked(screen, 1), kSetup, screen.Where("both fighters are locked"));
  g_checked_byte = 0;
  return walk;
}

// The defect is walked only after the same walk without it, and what goes wrong around it is a failure of the setup, which
// its verdict does not accept.
void TestOnlinePictures(Screen& screen) {
  std::printf("the online select: a peer with a wide picture and one with a narrow picture\n");
  const Defect defect = std::exchange(g_defect, g_defect == Defect::kAspectInState ? Defect::kNone : g_defect);
  const int failures = g_failures;
  const PictureWalk healthy = WalkOnlinePictures(screen);
  g_defect = defect;
  if (defect != Defect::kAspectInState) return;
  Expect(g_failures == failures && healthy.differ == 0 && g_aspects_written == 0, kSetup, "the pictures agree without the defect");
  if (g_failures != failures) return;
  const PictureWalk defective = WalkOnlinePictures(screen);
  Expect(g_aspects_written == 3, kSetup, "the defect wrote both kinds of picture");
  Expect(defective.frames == healthy.frames, kSetup, "both walks have the same frames");
  Expect(defective.differ_in_the_byte > 0, kSetup, "the peers differ in the byte the defect wrote");
}

// Up from E. Honda wraps to Fei Long, on the open grid and on the game's own.
void TestClosedAkumaOnline(Screen& screen) {
  std::printf("the online select without Akuma\n");
  for (const uint8_t style : {kRemix, kClassic}) {
    for (const int bits : {0, 2, 4, 6}) {
      screen.Start(kOnline, style, Offer(bits));
      for (int side = 0; side < 2; ++side) {
        screen.Put(side, kHonda);
        screen.TickSide(side, PadBit(PadDirection::kUp));
        const std::string where = screen.Where("offer " + std::to_string(bits) + ", side " + std::to_string(side));
        Expect(screen.On(side) == kFeiLong, kMoves, where + ", up from E. Honda");
        screen.TickSide(side, PadBit(PadDirection::kDown));
        Expect(screen.On(side) == kHonda, kMoves, where + ", down from Fei Long");
      }
    }
  }
}

struct DefectCase {
  Defect defect;
  const char* name;
  std::set<std::string> caught;  // exactly the checks that fail with it
};
const DefectCase kDefects[] = {
    {Defect::kQuadsStay, "quads-stay", {kCellsP1, kCellsP2, kSecretCells, kPortraitP1, kPortraitP2, kNoOverlap, kMapFree}},
    {Defect::kP2Stays, "p2-stays", {kCellsP2, kPortraitP2, kNoOverlap}},
    {Defect::kPanelsLast, "panels-last", {kPanelsBehind}},
    {Defect::kAkumaAboveGrid, "akuma-above-grid", {kSecretCells, kNoOverlap, kMapFree}},
    {Defect::kExtrasBeside, "extras-beside", {kSecretCells, kNoOverlap, kSpritesApart}},
    {Defect::kBothGrids, "both-grids",
     {kCellsP1, kCellsP2, kSecretCells, kPortraitP1, kPortraitP2, kNoOverlap, kMapFree, kGuestScreen}},
    {Defect::kSpritesStay, "sprites-stay", {kTitle, kArcadeTexts, kPressStart, kSpritesApart}},
    {Defect::kTitleStays, "title-stays", {kTitle, kSpritesApart}},
    {Defect::kTimeUpRyu, "time-up-ryu", {kConfirmed}},
    {Defect::kArcadeLeftOut, "arcade-left-out",
     {kCellsP1, kCellsP2, kSecretCells, kPortraitMatches, kNoOverlap, kMapFree, kPanelsBehind, kCursorPlaced, kMoves,
      kSidesApart, kRoute, kConfirmed, kTitle, kArcadeTexts, kPressStart}},
    {Defect::kArcadeRejected, "arcade-rejected",
     {kCellsP1, kCellsP2, kSecretCells, kPortraitMatches, kNoOverlap, kMapFree, kPanelsBehind, kCursorPlaced, kMoves,
      kSidesApart, kRoute, kConfirmed, kTitle, kArcadeTexts, kPressStart,
      kSpritesApart}},
    {Defect::kCursorStays, "cursor-stays", {kCursorPlaced}},
    {Defect::kGuestMoves, "guest-moves", {kPortraitMatches, kMoves, kSidesApart, kRoute, kConfirmed, kReplay}},
    {Defect::kOldSideRoute, "old-side-route", {kMoves, kRoute}},
    {Defect::kLabelsStay, "labels-stay", {kLabels}},
    {Defect::kWrongFighter, "wrong-fighter", {kPortraitMatches, kMoves, kSidesApart, kRoute, kConfirmed, kReplay}},
    {Defect::kAspectInState, "aspect-in-state", {kSameState}},
};

const Build* g_build = nullptr;
fs::path g_source;

REX_FUNC(HarnessEntry) {
  Screen screen{*g_build, ctx, base};
  const bool ready = screen.Prepare(g_source / "assets/characters", g_source / "game/extracted");
  Expect(ready, kSetup, g_build->name);
  if (!ready) return;
  TestArcadeScene(screen);
  TestVersusScenes(screen);
  TestScenes(screen);
  TestOffers(screen);
  TestMoves(screen);
  TestConfirm(screen);
  TestTexts(screen);
  TestTheGuestsOwnScreens(screen);
  for (const uint8_t mode_id : {kArcade, kLocalMatch}) TestNarrowPicture(screen, mode_id);
  TestOnline(screen);
  TestOnlinePictures(screen);
  TestClosedAkumaOnline(screen);
  if (g_defect == Defect::kNone) TestLateJoin(screen);
  std::fflush(stdout);
}

bool RunGuestThread(rex::kernel::TitleRuntime& runtime, uint32_t entry) {
  auto thread = runtime.GetThreadRegistry().Launch(
      std::make_unique<rex::kernel::KernelThread>(runtime, 1 << 20, 0, entry, 0, 0, true, false));
  if (!thread) return false;
  runtime.GetThreadRegistry().GetObjectWaiter().WaitGuestObject(*thread, 0, 0, 0, nullptr);
  return true;
}

bool MakeInstall(const fs::path& game, const fs::path& install, bool update) {
  std::error_code ec;
  fs::remove_all(install, ec);
  fs::create_directories(install, ec);
  if (!fs::copy_file(game / "default.xex", install / "default.xex", ec)) return false;
  return !update || fs::copy_file(game / "default.xexp", install / "default.xexp", ec);
}

int SetupFailed(const char* what) {
  std::printf("setup failed: %s\n", what);
  return 1;
}

bool Run(const fs::path& install) {
  rex::ppc::PPCImage image = ssf2t::GuestImage(g_build->guest).GetImage();
  std::vector<PPCFuncMapping> mappings;
  for (const PPCFuncMapping* m = image.func_mappings; m->host; ++m) mappings.push_back(*m);
  const uint32_t entry = uint32_t(image.code_base + image.code_size - 4);
  if (mappings.empty() || mappings.back().address >= entry) return false;
  mappings.push_back({entry, HarnessEntry});
  mappings.push_back({0, nullptr});
  image.func_mappings = mappings.data();
  rex::kernel::RecompiledModule code("ssf2t_hd_remix", image);

  auto runtime = ssf2t::test::MakeTitleRuntime(code);
  const std::u8string root = install.u8string();
  if (!runtime || !runtime->GetTitlePaths().game_root.SetText(rex::SettingLayer::kRuntime,
                                                              std::string(root.begin(), root.end()))) {
    return false;
  }
  if (const auto loaded = runtime->Load(); !loaded) {
    std::printf("%s\n", loaded.error().message.c_str());
    return false;
  }
  const bool ran = RunGuestThread(*runtime, entry);
  runtime->Unload(rex::kernel::TitleUnloadReason::kAppStop);
  return ran;
}

// A run that hangs is a failure, not a wait.
void FailIfStuck(std::chrono::seconds limit) {
  std::thread([limit] {
    std::this_thread::sleep_for(limit);
    std::printf("FAIL the test did not finish\n");
    std::fflush(stdout);
    std::_Exit(3);
  }).detach();
}

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode == "base013") g_build = &kBase013;
  if (mode == "tu023") g_build = &kTitleUpdate023;
  const DefectCase* defect = nullptr;
  if (argc > 2) {
    for (const DefectCase& known : kDefects) {
      if (argv[2] == std::string("--defect=") + known.name) defect = &known;
    }
    if (!defect) g_build = nullptr;
  }
  if (!g_build || argc > 3) {
    std::printf("usage: %s base013|tu023 [--defect=<name>], where <name> is one of:\n", argv[0]);
    for (const DefectCase& known : kDefects) std::printf("  %s\n", known.name);
    return 2;
  }
  if (defect) g_defect = defect->defect;

  g_source = SSF2T_SOURCE_DIR;
  const fs::path game = g_source / "game/extracted";
  const bool update = g_build->guest == ssf2t::GuestVersion::kTitleUpdate023;
  if (!fs::exists(game / "default.xex") || !fs::exists(game / "flog_x360.fpg") ||
      (update && !fs::exists(game / "default.xexp"))) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }
  FailIfStuck(std::chrono::seconds(240));

  ssf2t::test::HeadlessApp app("ssf2t_select_screen_tests");
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  const fs::path install =
      rex::platform::GetExecutableFolder() / "select-screen-tmp" / (mode + "-" + (defect ? defect->name : "none"));
  if (!MakeInstall(game, install, update)) return SetupFailed("a copy of the game's executable");
  if (!Run(install)) return SetupFailed("the title did not load");
  const bool clean = app.Shutdown() == 0;

  std::printf("%s: %d checks, %d failures\n", mode.c_str(), g_checks, g_failures);
  if (!clean) return SetupFailed("the app did not shut down cleanly");
  if (!defect) return g_checks > 0 && g_failures == 0 ? 0 : 1;
  return ssf2t::test::ProveMutant({defect->name, defect->caught}, g_failed);
}

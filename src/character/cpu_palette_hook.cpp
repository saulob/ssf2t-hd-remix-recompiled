#include "character/cpu_palette.h"

#include <random>

#include <rex/ppc/hook.h>

#include "character/ultra_fighters.h"
#include "character/versus_cpu.h"
#include "guest_memory.h"
#include "netplay/fight_snapshot.h"
#include "netplay/guest_netplay.h"
#include "netplay_setting.h"
#include "port_settings.h"
#include "title_update_image.h"

namespace ssf2t::character {
namespace {

constexpr uint32_t kColourOffset = 0x3B1;
constexpr uint32_t kGamePlayersOffset = 0x397;
constexpr uint32_t kGameBonusStageOffset = 0x496;

// Never the game's own generator, which decides the fight.
std::minstd_rand& ColourRandom() {
  static std::minstd_rand random{std::random_device{}()};
  return random;
}

struct Shown {
  int character;
  FighterIdentity extra;
  bool operator==(const Shown&) const = default;
};

Shown ShownFighter(const netplay::GuestMemory& memory, uint32_t fighter, int side) {
  const int character = netplay::FighterCharacter(memory, fighter);
  const FighterIdentity requested = RequestedIdentity(side);
  const bool extra = HudShowsEvilRyu(UltraFightersEnabled(), requested, character) ||
                     HudShowsViolentKen(UltraFightersEnabled(), requested, character);
  return {character, extra ? requested : FighterIdentity::kGuest};
}

// Runs once per match, before the VS screen and the fight read the colour, and after the game's own choice.
template <typename G>
void ChooseCpuColour(uint8_t* base) {
  const CpuPalette palette = CpuPaletteFor(Settings().cpu_palette.Get()).palette;
  if (palette == CpuPalette::kRemix || NetplayTestRole(Settings().netplay_role.Get())) return;
  const netplay::GuestMemory memory{base};
  const uint32_t game = memory.U32(G::kFightWork);
  if (memory.U8(game + kGameAttractOffset) != 0 || memory.U8(game + kGameBonusStageOffset) != 0) return;
  const uint8_t mode = memory.U8(G::kGameMode);
  const int side = CpuPaletteSide(mode, memory.U8(game + kGamePlayersOffset), GlobalVersusCpu().SideIn(mode));
  if (side < 0) return;
  const uint32_t block = memory.U32(G::kFighterBlockPointer);
  const uint32_t cpu = block + netplay::kFighterOffsets[side], player = block + netplay::kFighterOffsets[1 - side];
  const Shown shown = ShownFighter(memory, cpu, side);
  if (shown.extra != FighterIdentity::kGuest) return;  // one palette, which is who they are
  const bool mirror = shown == ShownFighter(memory, player, 1 - side);
  const int rival = mirror ? memory.U8(player + kColourOffset) : kKeepColour;
  const uint32_t roll = palette == CpuPalette::kRandom ? uint32_t(ColourRandom()()) : 0;
  const int colour = PickCpuColour(palette, shown.character, rival, roll);
  if (colour != kKeepColour) GuestStore8(base, cpu + kColourOffset, uint8_t(colour));
}

}  // namespace
}  // namespace ssf2t::character

REX_EXTERN(__imp__base013_sub_82381388);
REX_HOOK_RAW(base013_sub_82381388) {
  __imp__base013_sub_82381388(ctx, base);
  ssf2t::character::ChooseCpuColour<ssf2t::netplay::Base013Netplay>(base);
}

#if SSF2T_TITLE_UPDATE_IMAGE
REX_EXTERN(__imp__tu023_sub_82381458);
REX_HOOK_RAW(tu023_sub_82381458) {
  __imp__tu023_sub_82381458(ctx, base);
  ssf2t::character::ChooseCpuColour<ssf2t::netplay::TitleUpdate023Netplay>(base);
}
#endif

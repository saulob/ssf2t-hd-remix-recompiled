#include "character/ultra_fighters.h"

#include "character/akuma.h"
#include "character/character_packages.h"
#include "character/secret_select.h"
#include "character/ultra_move_memory.h"
#include "character/violent_ken_data.h"
#include "netplay_setting.h"
#include "online_runtime.h"
#include "port_settings.h"

namespace ssf2t::character {

bool UltraFightersEnabled() { return Settings().enable_ultra_fighters.Get(); }

SecretCells SecretCellsFor(uint8_t game_mode) {
  SecretCellInputs in;
  in.online_select = OnlineSelectMode(game_mode);
  in.developer_netplay = NetplayTestRole(Settings().netplay_role.Get());
  in.akuma_option = AkumaEnabled();
  in.ultra_option = UltraFightersEnabled() && !UltraMoveMemoryRefused();
  in.evil_ryu_packages = EvilRyuPackagesReady();
  in.violent_ken_packages = ViolentKenPackagesReady();
  in.violent_ken_gameplay = ViolentKenGameplayReady();
  if (in.online_select) in.negotiated = ActiveOnlineSecrets();
  return ResolveSecretCells(in);
}

}  // namespace ssf2t::character

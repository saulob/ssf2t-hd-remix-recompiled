// Evil Ryu and Violent Ken after the guest memory for their moves was refused: the select no longer offers them, and
// Akuma, who needs none, stays. No game files. Run: ssf2t_ultra_offer_tests [--defect=offered_without_memory]

#include <cstdio>
#include <string>

#include <rex/settings_registry.h>

#include "character/akuma.h"
#include "character/character_packages.h"
#include "character/secret_select.h"
#include "character/ultra_move_memory.h"
#include "character/violent_ken_data.h"
#include "defect_switch.h"
#include "native_checks.h"
#include "online_runtime.h"
#include "port_settings.h"

namespace ssf2t {
online::SecretSet ActiveOnlineSecrets() { return {true, true, true}; }
namespace character {
bool AkumaEnabled() { return true; }
bool EvilRyuPackagesReady() { return true; }
bool ViolentKenPackagesReady() { return true; }
bool ViolentKenGameplayReady() { return true; }
}  // namespace character
}  // namespace ssf2t

namespace {

using namespace ssf2t::test;
namespace character = ssf2t::character;

constexpr char kOffered[] = "with their memory the extra fighters are offered";
constexpr char kWithdrawn[] = "without their memory the extra fighters are not offered";
constexpr uint8_t kOfflineModes[] = {0, 1, 2};

void RunChecks() {
  for (const bool refused : {false, true}) {
    character::g_ultra_move_memory_refused = refused;
    for (const uint8_t mode : kOfflineModes) {
      const character::SecretCells cells = character::SecretCellsFor(mode);
      Expect(cells.akuma && cells.evil_ryu == !refused && cells.violent_ken == !refused, refused ? kWithdrawn : kOffered,
             "game mode " + std::to_string(mode));
    }
  }
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  const std::string option = argc > 1 ? argv[1] : "";
#ifdef SSF2T_HAS_DEFECTS
  const bool known = option == "--defect=offered_without_memory";
#else
  const bool known = false;
#endif
  if (argc > 2 || (argc == 2 && !known)) {
    std::printf("usage: %s [--defect=offered_without_memory]\n", argv[0]);
    return 2;
  }
  (void)ssf2t::Settings().enable_ultra_fighters.Set(rex::SettingLayer::kRuntime, true);
  if (!ssf2t::Settings().enable_ultra_fighters.Get()) return SetupFailed("the option of the extra fighters does not change");
  RunChecks();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  if (!known) return g_failures == 0 ? 0 : 1;
  if (g_failures != 0) return SetupFailed("the checks fail without the defect, so it proves nothing");

  std::printf("with the defect\n");
  g_defective = true;
  g_defect = "offered_without_memory";
  RunChecks();
  const bool caught = g_failed.contains(kWithdrawn) && !g_failed.contains(kOffered);
  std::printf("%s\n", caught ? "the defect is detected" : "the defect went unnoticed, or broke something else");
  return caught ? 0 : 1;
}

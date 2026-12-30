#pragma once

// A real online match inside the menus of menu_engine_tests.cpp: only the program that also has fight_player.cpp sets it.

#include <cstdint>
#include <optional>
#include <string>

namespace ssf2t::test {

struct LiveOrder {
  std::string verb, what, style;
};

struct LiveFight {
  std::string reason;  // "over" when the game left the fight by itself
  int rounds[2] = {};
};

struct LiveMatch {
  int (*open)(int argc, char** argv);  // not 0: the program ends with it
  std::string (*name)();
  std::string (*defect)();
  void (*ready)();
  void (*turn)();  // the network, the service and what the driver asks of them
  void (*wait)();
  std::optional<LiveOrder> (*take)();  // what the driver asks of the menus
  LiveFight (*fight)(const LiveOrder& order);
  void (*say)(const std::string& line);
  void (*close)();
};
inline const LiveMatch* g_live = nullptr;

// Whether the other player still has frames to run on guesses while this one stays at his frame.
bool OtherPlayerCanGuessOn(bool title_update);

}  // namespace ssf2t::test

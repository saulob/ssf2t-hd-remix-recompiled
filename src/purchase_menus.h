#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ssf2t {

// The menu native that opens the console's marketplace.
struct Base013PurchaseMenus {
  static constexpr const char* kName = "base013";
  static constexpr uint32_t kBuyFullVersion = 0x823C96C8;
};

struct TitleUpdate023PurchaseMenus {
  static constexpr const char* kName = "tu023";
  static constexpr uint32_t kBuyFullVersion = 0x823C9CC0;
};

// The menu flows that lead to the game's Buy the Game screens. An install that may start owns the full game, so the port
// removes those states before the game reads them.
inline constexpr std::string_view kPurchaseFlows[] = {"gameflow_fsm",         "pause_menu_fsm",
                                                      "multiplayer_game_fsm", "versus_mode_fsm",
                                                      "single_player_game_fsm", "upsell_fsm"};

inline constexpr size_t kMenuFlowHead = 256;

// The flow a document describes, from its first kMenuFlowHead bytes; empty when it is not a flow.
std::string_view MenuFlowName(std::string_view head);

enum class PurchaseRemoval {
  kNone,          // nothing in the document sells the game
  kRemoved,       // the layout the game ships, without its purchase states
  kCutOff,        // another layout: its purchase states are still there and nothing leads to them
  kUnsafeLayout,  // cutting them off would leave no start or no Exit Game; the document is left whole
};

// Erases the purchase states of a flow document and sends what led to them back to the menu it came from. The game's own
// license checks stay. Exit Game keeps its confirmation, the only part of upsell_fsm that is left.
// Another layout is only made safe for a licensed game, the only kind that starts.
PurchaseRemoval RemovePurchaseStates(std::string& xml);

}  // namespace ssf2t

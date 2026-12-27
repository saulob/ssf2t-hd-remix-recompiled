// Bug report SSF2-3HBC4R: the game's own menu flows without their purchase states, walked with and without a license.
// Exits 77 without the game files.
// Run: ssf2t_purchase_menus_tests
//      ssf2t_purchase_menus_defect_tests --defect=<name in kCounterproofs>

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "defect_switch.h"
#include "menu_flow.h"
#include "native_checks.h"
#include "online_menu.h"
#include "purchase_menus.h"

namespace fs = std::filesystem;
using namespace ssf2t::test;
using Documents = std::map<std::string, std::string>;

namespace {

constexpr char kRemoved[] = "every purchase state leaves the menu flows";
constexpr char kWhole[] = "other documents and layouts that cannot be made safe stay whole";
constexpr char kCutOff[] = "another layout keeps its menus and nothing leads to its offers";
constexpr char kRefused[] = "a layout without a start or an Exit Game is refused";
constexpr char kNoSale[] = "no menu sells the game";
constexpr char kBack[] = "a route that sold the game shows its own menu again";
constexpr char kPlays[] = "a licensed route reaches its game";
constexpr char kExit[] = "Exit Game asks, then leaves or stays";
constexpr char kSmoothing[] = "Game Settings has no Network Smoothing row";
constexpr char kNoticed[] = "the walks notice the purchase screens the game ships";

const DefectCase<std::string_view> kCounterproofs[] = {
    {"flows_left", "flows_left", {kRemoved, kNoSale, kBack, kExit, kCutOff, kRefused}, {}},
    {"offers_left", "offers_left", {kCutOff, kRefused}, {}},
    {"dead_end", "dead_end", {kCutOff}, {}},
    {"starts_on_an_offer", "starts_on_an_offer", {kRefused, kWhole}, {}},
    {"exit_game_lost", "exit_game_lost", {kRefused, kWhole}, {}},
    {"menu_not_shown", "menu_not_shown", {kBack}, {}},
    {"half_edited", "half_edited", {kWhole, kCutOff, kRefused}, {}},
    {"smoothing_left", "smoothing_left", {kSmoothing}, {}},
};

struct Route {
  const char* document;
  const char* from;
  std::vector<const char*> signals;
  const char* screen;  // on top before the route, and again after it without a license
  const char* back;
  const char* intro;
  const char* plays;  // the state or the call of a licensed game
};
const Route kRoutes[] = {
    {"single_player_game_fsm", "ArcadeModeSelect_control_i000", {"accept_arcademode2"}, "ArcadeModeSelect",
     "ArcadeModeSelect_control_i000", "ArcadeModeSelect_intro", "Difficulty_Select_i000"},
    {"single_player_game_fsm", "ArcadeModeSelect_control_i000", {"accept_arcademode4"}, "ArcadeModeSelect",
     "ArcadeModeSelect_control_i000", "ArcadeModeSelect_intro", "Difficulty_Select_i000"},
    {"single_player_game_fsm", "DifficultySelect_control_i000", {"accept_hard"}, "DifficultySelect",
     "DifficultySelect_control_i000", "DifficultySelect_intro", "in_game_i000"},
    {"single_player_game_fsm", "SinglePlayerGame_control_i000", {"accept_TrainingModeSelect"}, "SinglePlayerGame",
     "SinglePlayerGame_control_i000", "SinglePlayerGame_intro", "Training_Mode_Select_i000"},
    {"versus_mode_fsm", "VersusModeSelect_control_i000", {"accept_versusmode3", "screen_transition_done"},
     "VersusModeSelect", "VersusModeSelect_control_i000", "VersusModeSelect_intro", "LocalMatchLobby_i000"},
    {"versus_mode_fsm", "VersusModeSelect_control_i000", {"accept_versusmode4", "screen_transition_done"},
     "VersusModeSelect", "VersusModeSelect_control_i000", "VersusModeSelect_intro", "LocalMatchLobby_i000"},
    {"multiplayer_game_fsm", "player_unlocked___i000", {}, "MultiplayerGame", "MultiplayerGame_control_i000",
     "multiplayergame_intro", "GameFlowPush(player_match_fsm)"},
    {"multiplayer_game_fsm", "ranked_unlocked___i000", {}, "MultiplayerGame", "MultiplayerGame_control_i000",
     "multiplayergame_intro", "GameFlowPush(ranked_match_fsm)"},
    {"multiplayer_game_fsm", "tournament_unlocked___i000", {}, "MultiplayerGame", "MultiplayerGame_control_i000",
     "multiplayergame_intro", "GameFlowPush(tournament_match_fsm)"},
};

class Walk {
 public:
  Walk(const Documents& documents, bool licensed, int mode = 0) : documents_(documents), flow_(documents_) {
    // Their screens need a running title, so a walk ends where they would be pushed.
    for (const char* name : {"player_match_fsm", "ranked_match_fsm", "tournament_match_fsm"}) documents_.erase(name);
    flow_.engine_rules = true;
    auto& natives = flow_.natives;
    for (const char* no : {"IsPS3", "IsTradeshow", "IsDebugBuild", "SaveOperationInProgress", "ShouldExitToMainMenu",
                           "HasAcceptedInvitationToGame", "HasAcceptedTournamentInvitationToGame", "GameFlowIsOnStack",
                           "IsNewlyPressedPF", "UIElement_GetPosX", "UIElement_GetColor_FloatsA", "UIElement_IsUIAnimPlaying",
                           "UIActivationGrid_GetCurrentIndex", "GetHitboxDrawState", "UpdateHUD",
                           "UI_LocalLobbyUpdateData", "GeneralScreenInput"}) {
      natives[no] = [](const std::string&) { return false; };
    }
    for (const char* yes : {"RequestSignIn", "RequestOnlineSignIn"}) {
      natives[yes] = [](const std::string&) { return true; };
    }
    natives["IsFullVersion"] = [licensed](const std::string&) { return licensed; };
    natives["BuyFullVersion"] = [this](const std::string&) { return sold_ = true, false; };
    natives["UIScreen_Push"] = [this](const std::string& screen) {
      sold_ = sold_ || screen == "Upsell" || screen.starts_with("MainMenuTrial") || screen == "PauseMenu_Demo";
      screens_.push_back(screen);
      return true;
    };
    natives["UIScreen_Pop"] = [this](const std::string&) {
      if (!screens_.empty()) screens_.pop_back();
      return true;
    };
    natives["UIScreen_PopUntilIsTop"] = [this](const std::string& screen) {
      while (!screens_.empty() && screens_.back() != screen) screens_.pop_back();
      return false;
    };
    natives["UIScreen_IsTop"] = [this](const std::string& screen) { return !screens_.empty() && screens_.back() == screen; };
    natives["UIScreen_IsOnStack"] = [this](const std::string& screen) {
      return std::ranges::find(screens_, screen) != screens_.end();
    };
    flow_.numbers["GetGameMode"] = [mode] { return mode; };
    flow_.numbers["GetErrorLevel"] = [] { return 0; };
  }
  Walk(const Walk&) = delete;

  void Start(const std::string& document, const std::string& state, std::vector<std::string> screens = {}) {
    screens_ = std::move(screens);
    flow_.Start(document, document + "_" + state);
    Frames();
  }
  void Send(const char* signal) {
    flow_.Send(signal);
    Frames();
  }
  bool At(const std::string& document, const std::string& state) const {
    return flow_.document() == document && flow_.state() == document + "_" + state;
  }
  bool Called(const std::string& call) const { return flow_.Called(call); }
  bool Visited(const std::string& state) const { return flow_.Visited(state); }
  const std::vector<std::string>& screens() const { return screens_; }
  bool sold() const { return sold_; }
  std::string error() const { return flow_.error(); }

 private:
  // A screen pops once per frame.
  void Frames() {
    for (int frame = 0; frame < 8; ++frame) flow_.Settle();
  }

  Documents documents_;
  MenuFlow flow_;
  std::vector<std::string> screens_;
  bool sold_ = false;
};

std::string Case(const std::string& what, bool licensed, const Walk& walk) {
  return what + (licensed ? ", licensed" : ", without a license") + (walk.error().empty() ? "" : ", " + walk.error());
}

Documents WithoutPurchases(const Documents& original) {
  Documents documents = original;
  for (auto& [name, xml] : documents) {
    const std::string before = xml;
    const ssf2t::PurchaseRemoval removal = ssf2t::RemovePurchaseStates(xml);
    if (std::ranges::find(ssf2t::kPurchaseFlows, name) == std::end(ssf2t::kPurchaseFlows)) {
      Expect(removal == ssf2t::PurchaseRemoval::kNone && xml == before, kWhole, name);
    } else {
      Expect(removal == ssf2t::PurchaseRemoval::kRemoved, kRemoved, name);
    }
  }
  return documents;
}

void Replace(std::string& text, const std::string& from, const std::string& to) {
  for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) text.replace(at, from.size(), to);
}

struct Offered {
  const char* document;
  std::vector<const char*> states;  // the last one is what the port's own edits look for last
};
const Offered kOffered[] = {
    {"gameflow_fsm", {"Main_Menu_Trial_i000", "Main_Menu_Trial_PS3_i000", "Upsell_i000", "Full_Game_Activated_i000"}},
    {"pause_menu_fsm", {"Demo_Pause_Menu_i000", "trial_ps3__i000", "outro_wait_i001", "upsell_i000", "upsell_i001"}},
    {"multiplayer_game_fsm", {"upsell_i000"}},
    {"versus_mode_fsm", {"upsell_i000"}},
    {"single_player_game_fsm", {"upsell_i000", "upsell_i001", "upsell_i002", "To_DifficultySelect_control_i000"}},
    {"upsell_fsm",
     {"ps3___i000", "Check_return_to_arcade___hack_i000", "Upsell_i000", "Upsell_ps3_i000", "Upsell_with_return_i000",
      "Blade_purchase_screen_i000"}},
};

// The states that sell the game under other names: all of them, or the last one alone.
std::string Renamed(std::string xml, const Offered& offered, bool all) {
  for (const char* state : offered.states) {
    if (!all && state != offered.states.back()) continue;
    const std::string name = "\"" + std::string(offered.document) + "_" + state;
    Replace(xml, name + "\"", name + "_moved\"");
  }
  return xml;
}

std::string StateOf(const Offered& offered) { return std::string(offered.document) + "_" + offered.states[0]; }

// Two new items on a menu: one opens an offer, the other a state that a licensed game would never leave.
std::string WithNewItems(std::string xml, const std::string& menu, const std::string& offer) {
  const auto to = [](const std::string& state, const std::string& signal) {
    return "<Transition dst=\"" + state + "\"><signal>" + signal + "</signal></Transition>";
  };
  const size_t state = xml.find("<State name=\"" + menu + "\"");
  if (state == std::string::npos) return {};
  xml.insert(xml.find("</State>", state), to(offer, "accept_NewOffer") + to("new_question", "accept_NewQuestion"));
  const std::string question = "<State name=\"new_question\">" + to(menu, "IsPS3();") + to(offer, "return 1;") + "</State>";
  return xml.insert(xml.rfind("</FSM>"), question);
}

Documents OtherLayout(const Documents& original, bool all) {
  Documents documents = original;
  for (const Offered& offered : kOffered) {
    std::string& xml = documents.at(offered.document);
    xml = Renamed(xml, offered, all);
    Expect(ssf2t::RemovePurchaseStates(xml) == ssf2t::PurchaseRemoval::kCutOff, kCutOff,
           std::string(offered.document) + (all ? ", every purchase state renamed" : ", one purchase state renamed"));
  }
  return documents;
}

void NewItems(const Documents& original) {
  for (const auto& [document, menu, top, offer] :
       {std::array{"single_player_game_fsm", "SinglePlayerGame_control_i000", "SinglePlayerGame", "upsell_i000"},
        std::array{"versus_mode_fsm", "VersusModeSelect_control_i000", "VersusModeSelect", "upsell_i000"},
        std::array{"multiplayer_game_fsm", "MultiplayerGame_control_i000", "MultiplayerGame", "upsell_i000"}}) {
    const std::string prefix = std::string(document) + "_";
    Documents documents = original;
    std::string& xml = documents.at(document);
    xml = WithNewItems(xml, prefix + menu, prefix + offer);
    const bool cut = !xml.empty() && ssf2t::RemovePurchaseStates(xml) == ssf2t::PurchaseRemoval::kCutOff;
    Expect(cut, kCutOff, std::string(document) + ", new items");
    for (const char* item : {"accept_NewOffer", "accept_NewQuestion"}) {
      if (!cut) break;
      Walk walk(documents, true);
      const std::vector<std::string> before{"Logo", top};
      walk.Start(document, menu, before);
      walk.Send(item);
      Expect(!walk.sold() && walk.At(document, menu) && walk.screens() == before, kCutOff, std::string(document) + ", " + item);
    }
  }
}

// The offer is somewhere else than in the game's own flows, or written in another way.
void OtherOffers(const Documents& original) {
  for (const char* call : {"BuyFullVersion();", "buyfullversion ( );", "UIScreen_Push( Upsell );", "UIScreen_Push(\"MainMenuTrial\");",
                           "GameFlowPush(upsell_fsm);"}) {
    std::string xml = original.at("help_options_fsm");
    xml.insert(xml.rfind("</FSM>"), "<State name=\"new_menu\"><Transition dst=\"new_menu\"><signal>go_back</signal></Transition></State>"
                                      "<State name=\"new_offer\"><entry>" + std::string(call) + "</entry></State>");
    xml = WithNewItems(xml, "new_menu", "new_offer");
    const bool cut = ssf2t::RemovePurchaseStates(xml) == ssf2t::PurchaseRemoval::kCutOff;
    Expect(cut && xml.find("accept_NewOffer") == std::string::npos && xml.find("accept_NewQuestion") == std::string::npos, kCutOff, call);
  }
}

void Refused(const std::string& changed, const std::string& where) {
  std::string xml = changed;
  Expect(ssf2t::RemovePurchaseStates(xml) == ssf2t::PurchaseRemoval::kUnsafeLayout, kRefused, where);
  Expect(xml == changed, kWhole, where);
}

void UnsafeLayouts(const Documents& original) {
  for (const Offered& offered : kOffered) {
    const std::string name = offered.document;
    const std::string xml = Renamed(original.at(name), offered, false);

    std::string opens = xml;
    const size_t start = opens.find("dst=\"", opens.find("<EmptyNode name=\"initial\">")) + 5;
    opens.replace(start, opens.find('"', start) - start, StateOf(offered));
    Refused(opens, name + " starts on an offer");
    Refused(xml.substr(0, xml.rfind("</FSM>")), name + " cut short");
    std::string twice = xml;
    twice.insert(twice.rfind("</FSM>"), "<State name=\"twin\"></State><State name=\"twin\"></State>");
    Refused(twice, name + " with two states of one name");
    const std::string& shipped = original.at(name);
    Refused(shipped.substr(0, shipped.rfind("</FSM>")), name + " as shipped, cut short");
  }
  std::string leaves = Renamed(original.at("gameflow_fsm"), kOffered[0], false);
  const size_t signal = leaves.find("accept_ReturnToArcade");
  const size_t exit = leaves.rfind("dst=\"", signal) + 5;
  leaves.replace(exit, leaves.find('"', exit) - exit, StateOf(kOffered[0]));
  Refused(leaves, "Exit Game opens an offer");
}

void LineEndings(const Documents& original) {
  for (const std::string_view name : ssf2t::kPurchaseFlows) {
    const std::string& xml = original.at(std::string(name));
    const bool crlf = xml.find("\r\n") != std::string::npos;
    std::string other;
    for (const char c : xml) {
      if (c == '\r') continue;
      if (c == '\n' && !crlf) other += '\r';
      other += c;
    }
    Expect(ssf2t::RemovePurchaseStates(other) == ssf2t::PurchaseRemoval::kRemoved, kRemoved,
           std::string(name) + ", other line endings");
  }
}

void Menus(const Documents& documents, bool licensed) {
  Walk main(documents, licensed);
  main.Start("gameflow_fsm", "Check_Trial_i000");
  Expect(!main.sold() && main.At("gameflow_fsm", "Main_Menu_control_i000") && main.screens() == std::vector<std::string>{"MainMenu"},
         kNoSale, Case("the main menu", licensed, main));
  for (const int mode : {0, 2}) {
    Walk pause(documents, licensed, mode);
    pause.Start("pause_menu_fsm", "Check_full_version_i000");
    const std::vector<std::string> shown{mode == 2 ? "PauseMenu_Training" : "PauseMenu_Regular"};
    Expect(!pause.sold() && pause.At("pause_menu_fsm", "PauseMenu_control_i000") && pause.screens() == shown, kNoSale,
           Case("the pause menu of mode " + std::to_string(mode), licensed, pause));
  }
}

void Routes(const Documents& documents, bool licensed) {
  for (const Route& route : kRoutes) {
    Walk walk(documents, licensed);
    const std::vector<std::string> before{"Logo", route.screen};
    walk.Start(route.document, route.from, before);
    for (const char* signal : route.signals) walk.Send(signal);
    const std::string where = Case(std::string(route.from) + (route.signals.empty() ? "" : std::string(" ") + route.signals[0]),
                                   licensed, walk);
    Expect(!walk.sold(), kNoSale, where);
    if (licensed) {
      const bool call = std::string_view(route.plays).ends_with(")");
      Expect(walk.error().empty() && (call ? walk.Called(route.plays) : walk.At(route.document, route.plays)), kPlays, where);
    } else {
      Expect(walk.error().empty() && walk.At(route.document, route.back) && walk.screens() == before &&
                 walk.Called(std::string("UIEvent_SendToAllScreens(") + route.intro + ")"),
             kBack, where);
    }
  }
}

void ExitGame(const Documents& documents, bool licensed) {
  Walk walk(documents, licensed);
  const std::vector<std::string> main{"MainMenu"};
  walk.Start("gameflow_fsm", "Main_Menu_control_i000", main);
  for (int cycle = 1; cycle <= 3; ++cycle) {
    const char* answer = cycle < 3 ? "accept_No" : "accept_Yes";
    walk.Send("accept_ReturnToArcade");
    walk.Send("outro_screen_transition_done");
    const std::string where = Case("cycle " + std::to_string(cycle), licensed, walk);
    Expect(!walk.sold() && walk.At("upsell_fsm", "Confirm_Leaving_i000") && walk.screens().back() == "ConfirmationPopup", kExit, where);
    walk.Send(answer);
    Expect(walk.error().empty() && walk.At("gameflow_fsm", "Main_Menu_control_i000") && walk.screens() == main &&
               walk.Called("ExitToArcade()") == (cycle == 3),
           kExit, where + ", " + answer);
  }
}

std::string ScreenSet(const fs::path& archive) {
  constexpr size_t kEnd = 0x200000, kAlignment = 0x800;
  std::ifstream in(archive, std::ios::binary);
  std::vector<uint8_t> data(kEnd);
  in.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size()));
  for (size_t at = 0; in && at < kEnd; at += kAlignment) {
    if (data[at] != 0x78) continue;
    std::string text = Inflate(data, at);
    if (text.substr(0, 64).find("<UIScreenSet>") != std::string::npos && text.find("<name>GameSettings</name>") != std::string::npos) {
      return text;
    }
  }
  return {};
}

// The row would be the one a license locks; it stores a delay that only the original netcode reads.
void NetworkSmoothing(const std::string& screens) {
  const auto rows = [](const std::string& xml) {
    const size_t at = xml.find("<name>GameSettings</name>");
    const std::string grid = xml.substr(at, xml.find("</UIActivationGrid>", at) - at);
    return std::pair(std::count(grid.begin(), grid.end(), '<'), grid.find("<name>inputDelay_values</name>") != std::string::npos);
  };
  const auto patch = ssf2t::PatchScreenSet(screens);
  const bool patched = patch && patch->network_smoothing;
  const auto before = rows(screens), after = rows(patched ? patch->xml : screens);
  // One row is an opening and a closing tag around a named element.
  Expect(patched && before.second && !after.second && before.first - after.first == 4, kSmoothing, "the game's own screen");
}

void OriginalsSell(const Documents& original) {
  Walk main(original, false);
  main.Start("gameflow_fsm", "Check_Trial_i000");
  Expect(main.sold(), kNoticed, "the main menu");
  for (const Route& route : kRoutes) {
    Walk walk(original, false);
    walk.Start(route.document, route.from, {"Logo", route.screen});
    for (const char* signal : route.signals) walk.Send(signal);
    Expect(walk.sold(), kNoticed, route.from);
  }
}

void All(const Documents& original, const std::string& screens) {
  const Documents documents = WithoutPurchases(original);
  LineEndings(original);
  OriginalsSell(original);
  for (const bool licensed : {true, false}) {
    Menus(documents, licensed);
    Routes(documents, licensed);
    ExitGame(documents, licensed);
  }
  // Only licensed games run, so another layout is only walked with a license.
  for (const bool all : {true, false}) {
    const Documents other = OtherLayout(original, all);
    Menus(other, true);
    Routes(other, true);
    ExitGame(other, true);
  }
  NewItems(original);
  OtherOffers(original);
  UnsafeLayouts(original);
  NetworkSmoothing(screens);
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  constexpr std::string_view kOption = "--defect=";
  const std::string option = argc > 1 ? argv[1] : "";
  const DefectCase<std::string_view>* known = nullptr;
#if defined(SSF2T_HAS_DEFECTS)
  for (const auto& proof : kCounterproofs) {
    if (option == std::string(kOption) + proof.name) known = &proof;
  }
#endif
  if (argc > 2 || (argc > 1 && !known)) {
    std::printf("usage: %s [%s<name>], where <name> is one of:\n", argv[0], kOption.data());
    for (const auto& proof : kCounterproofs) std::printf("  %s\n", proof.name);
    return 2;
  }
  const fs::path archive = fs::path(SSF2T_SOURCE_DIR) / "game/extracted/flog_x360.fpg";
  if (!fs::exists(archive)) {
    std::printf("not run: the game files are not on this machine\n");
    return 77;
  }
  const Documents original = FlowDocuments(archive);
  const std::string screens = ScreenSet(archive);
  const bool all = std::ranges::all_of(ssf2t::kPurchaseFlows, [&](std::string_view name) { return original.contains(std::string(name)); });
  if (!all || screens.empty()) return SetupFailed("the menu documents were not found in the archive");

  All(original, screens);
  const int baseline_failures = g_failures;
  if (known && !baseline_failures) {
    std::printf("with the defect %s\n", known->name);
    g_defect = known->defect;
    g_defective = true;
    All(original, screens);
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return Verdict(known, baseline_failures);
}

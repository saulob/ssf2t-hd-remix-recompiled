#include "purchase_menus.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <iterator>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace ssf2t {
namespace {

constexpr size_t npos = std::string::npos;

struct Span {
  size_t begin = 0;
  size_t end = 0;
};

enum class Edit { kRedirect, kEraseTransition, kEraseState };

struct FlowEdit {
  Edit edit;
  std::string_view state;
  std::string_view match = {};   // the transition: its destination for kRedirect, its signal for kEraseTransition
  std::string_view to = {};
  std::string_view action = {};  // takes the place of the redirected transition's own action
};

// State names are without the prefix every state of the document has.
constexpr FlowEdit kGameflowEdits[] = {
    {Edit::kRedirect, "Check_Trial_i000", "Main_Menu_Trial_i000", "Main_Menu_i000"},
    {Edit::kRedirect, "Check_Trial_i001", "Main_Menu_Trial_PS3_i000", "Main_Menu_PS3_i000"},
    {Edit::kRedirect, "full_or_not_ps3_i000", "Upsell_i000", "To_Main_Menu_i000"},
    {Edit::kEraseTransition, "Main_Menu_control_i000", "accept_UnlockFullGame"},
    {Edit::kEraseTransition, "Pop_to_MainMenu_i000", "UIScreen_IsTop(MainMenuTrial);"},
    {Edit::kEraseTransition, "Pop_to_MainMenu_i000", "UIScreen_IsTop(MainMenuTrial_ps3);"},
    {Edit::kEraseTransition, "To_Main_Menu_i000", "UIScreen_IsOnStack(MainMenuTrial);"},
    {Edit::kEraseTransition, "To_Main_Menu_i000", "UIScreen_IsOnStack(MainMenuTrial_ps3);"},
    {Edit::kEraseState, "Main_Menu_Trial_i000"},
    {Edit::kEraseState, "Main_Menu_Trial_PS3_i000"},
    {Edit::kEraseState, "Upsell_i000"},
    {Edit::kEraseState, "Full_Game_Activated_i000"},
};

constexpr FlowEdit kPauseEdits[] = {
    {Edit::kRedirect, "Check_full_version_i000", "trial_ps3__i000", "ps3___i000"},
    {Edit::kRedirect, "full_or_not_ps3_i000", "outro_wait_i001", "To_Pause_Menu_i000"},
    {Edit::kEraseTransition, "PauseMenu_control_i000", "accept_UnlockFullGame"},
    {Edit::kEraseTransition, "Pop_to_PauseMenu_i000", "UIScreen_IsTop(PauseMenu_Demo);"},
    {Edit::kEraseState, "trial_ps3__i000"},
    {Edit::kEraseState, "Demo_Pause_Menu_i000"},
    {Edit::kEraseState, "outro_wait_i001"},
    {Edit::kEraseState, "upsell_i000"},
    {Edit::kEraseState, "upsell_i001"},
};

constexpr FlowEdit kMultiplayerEdits[] = {
    {Edit::kRedirect, "player_unlocked___i000", "upsell_i000", "To_MultiplayerGame_i000"},
    {Edit::kRedirect, "ranked_unlocked___i000", "upsell_i000", "To_MultiplayerGame_i000"},
    {Edit::kRedirect, "tournament_unlocked___i000", "upsell_i000", "To_MultiplayerGame_i000"},
    {Edit::kEraseState, "upsell_i000"},
};

// The menus below pop the purchase screen on the way back. With none pushed, the menu itself is shown again.
constexpr FlowEdit kVersusEdits[] = {
    {Edit::kRedirect, "unlocked___i000", "upsell_i000", "VersusModeSelect_control_i000",
     "UIEvent_SendToAllScreens(middletoright_trans); UIEvent_SendToAllScreens(Akuma_ParticleSpawn_175); "
     "UIEvent_SendToAllScreens(VersusModeSelect_intro);"},
    {Edit::kEraseState, "upsell_i000"},
};

constexpr FlowEdit kSinglePlayerEdits[] = {
    {Edit::kRedirect, "unlocked___i001", "upsell_i000", "ArcadeModeSelect_control_i000",
     "UIEvent_SendToAllScreens(ArcadeModeSelect_intro);"},
    {Edit::kRedirect, "unlocked___i002", "upsell_i001", "SinglePlayerGame_control_i000",
     "UIEvent_SendToAllScreens(SinglePlayerGame_intro);"},
    {Edit::kRedirect, "unlocked___i000", "upsell_i002", "DifficultySelect_control_i000",
     "UIEvent_SendToAllScreens(DifficultySelect_intro);"},
    {Edit::kEraseState, "upsell_i000"},
    {Edit::kEraseState, "upsell_i001"},
    {Edit::kEraseState, "upsell_i002"},
    {Edit::kEraseState, "To_DifficultySelect_control_i000"},
};

constexpr FlowEdit kExitGameEdits[] = {
    {Edit::kRedirect, "Check_Full_Version_i000", "ps3___i000", "Confirm_Leaving_i000"},
    {Edit::kRedirect, "Under_Pause__i000", "exit_i000", "exit_i000"},
    {Edit::kEraseState, "ps3___i000"},
    {Edit::kEraseState, "Check_return_to_arcade___hack_i000"},
    {Edit::kEraseState, "Upsell_i000"},
    {Edit::kEraseState, "Upsell_ps3_i000"},
    {Edit::kEraseState, "Upsell_with_return_i000"},
    {Edit::kEraseState, "Blade_purchase_screen_i000"},
};

struct Flow {
  std::string_view name;
  const FlowEdit* begin;
  const FlowEdit* end;
};
constexpr Flow kFlows[] = {
    {kPurchaseFlows[0], std::begin(kGameflowEdits), std::end(kGameflowEdits)},
    {kPurchaseFlows[1], std::begin(kPauseEdits), std::end(kPauseEdits)},
    {kPurchaseFlows[2], std::begin(kMultiplayerEdits), std::end(kMultiplayerEdits)},
    {kPurchaseFlows[3], std::begin(kVersusEdits), std::end(kVersusEdits)},
    {kPurchaseFlows[4], std::begin(kSinglePlayerEdits), std::end(kSinglePlayerEdits)},
    {kPurchaseFlows[5], std::begin(kExitGameEdits), std::end(kExitGameEdits)},
};

constexpr std::string_view kPurchaseWords[] = {"BuyFullVersion", "accept_UnlockFullGame", "UIScreen_Push(Upsell)",
                                               "MainMenuTrial", "UIScreen_Push(PauseMenu_Demo)"};

std::string_view Trimmed(std::string_view text) {
  const size_t first = text.find_first_not_of(" \t\r\n");
  return first == npos ? std::string_view() : text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

// The one node named `name`, from its opening tag to the end of its closing one.
std::optional<Span> FindState(const std::string& xml, const std::string& name) {
  const std::string attribute = " name=\"" + name + "\"";
  const size_t at = xml.find(attribute);
  if (at == npos || xml.find(attribute, at + 1) != npos) return std::nullopt;
  const size_t begin = xml.rfind('<', at);
  if (begin == npos) return std::nullopt;
  const std::string close = "</" + xml.substr(begin + 1, at - begin - 1) + ">";
  const size_t end = xml.find(close, at);
  if (end == npos) return std::nullopt;
  return Span{begin, end + close.size()};
}

std::string_view Child(std::string_view transition, std::string_view tag) {
  const std::string open = "<" + std::string(tag) + ">", close = "</" + std::string(tag) + ">";
  const size_t begin = transition.find(open), end = transition.find(close);
  if (begin == npos || end == npos) return {};
  return Trimmed(transition.substr(begin + open.size(), end - begin - open.size()));
}

// The one transition of `state` that `matches`.
template <typename Matches>
std::optional<Span> FindTransition(const std::string& xml, Span state, Matches&& matches) {
  constexpr std::string_view kOpen = "<Transition ", kClose = "</Transition>";
  std::optional<Span> found;
  for (size_t at = xml.find(kOpen, state.begin); at < state.end; at = xml.find(kOpen, at + 1)) {
    const size_t tag_end = xml.find('>', at);
    if (tag_end == npos || xml[tag_end - 1] == '/') continue;
    const size_t end = xml.find(kClose, at);
    if (end == npos || end > state.end) return std::nullopt;
    if (!matches(std::string_view(xml).substr(at, end + kClose.size() - at))) continue;
    if (found) return std::nullopt;
    found = Span{at, end + kClose.size()};
  }
  return found;
}

void EraseLines(std::string& xml, Span span) {
  while (span.begin > 0 && (xml[span.begin - 1] == ' ' || xml[span.begin - 1] == '\t')) --span.begin;
  while (span.end < xml.size() && (xml[span.end] == '\r' || xml[span.end] == ' ' || xml[span.end] == '\t')) ++span.end;
  if (span.end < xml.size() && xml[span.end] == '\n') ++span.end;
  xml.erase(span.begin, span.end - span.begin);
}

std::string Redirected(std::string_view transition, const std::string& from, const std::string& to,
                       std::string_view action) {
  std::string out(transition);
  out.replace(out.find(from), from.size(), to);
  constexpr std::string_view kOpen = "<action>", kClose = "</action>";
  if (const size_t begin = out.find(kOpen); begin != npos) {
    EraseLines(out, {begin, out.find(kClose) + kClose.size()});
  }
  if (!action.empty()) {
    out.insert(out.rfind("</Transition>"), std::string(kOpen) + std::string(action) + std::string(kClose));
  }
  return out;
}

bool Apply(std::string& xml, const std::string& prefix, const FlowEdit& edit) {
  const std::optional<Span> state = FindState(xml, prefix + std::string(edit.state));
  if (!state) return false;
  if (edit.edit == Edit::kEraseState) {
    EraseLines(xml, *state);
    return true;
  }
  const std::string from = "dst=\"" + prefix + std::string(edit.match) + "\"";
  const std::optional<Span> transition = FindTransition(xml, *state, [&](std::string_view text) {
    return edit.edit == Edit::kRedirect ? text.substr(0, text.find('>')).find(from) != npos
                                        : Child(text, "signal") == edit.match;
  });
  if (!transition) return false;
  if (edit.edit == Edit::kEraseTransition) {
    EraseLines(xml, *transition);
    return true;
  }
  const size_t size = transition->end - transition->begin;
  const std::string to = "dst=\"" + prefix + std::string(edit.to) + "\"";
  xml.replace(transition->begin, size, Redirected(xml.substr(transition->begin, size), from, to, edit.action));
  return true;
}

std::set<std::string> Attributes(const std::string& xml, const std::string& name) {
  std::set<std::string> values;
  const std::string open = " " + name + "=\"";
  for (size_t at = xml.find(open); at != npos; at = xml.find(open, at + 1)) {
    const size_t begin = at + open.size();
    values.insert(xml.substr(begin, xml.find('"', begin) - begin));
  }
  return values;
}

// No purchase state is named any more and every transition still leads somewhere.
bool Complete(const std::string& xml) {
  if (std::ranges::any_of(kPurchaseWords, [&](std::string_view word) { return xml.find(word) != npos; })) return false;
  const std::set<std::string> states = Attributes(xml, "name"), targets = Attributes(xml, "dst");
  return xml.find("</FSM>") != npos && std::ranges::includes(states, targets);
}

// False when the document is not laid out as the game ships it; `xml` is then left between two layouts.
bool RemoveKnownStates(std::string& xml, std::string_view name) {
  const auto flow = std::ranges::find(kFlows, name, &Flow::name);
  if (flow == std::end(kFlows)) return false;
  const std::string prefix = std::string(name) + "_";
  for (const FlowEdit* edit = flow->begin; edit != flow->end; ++edit) {
    if (!Apply(xml, prefix, *edit)) return false;
  }
  return Complete(xml);
}

// ---- Any other layout: the offers are found by what they call, and nothing leads to them any more ----

struct Exit {
  Span span;
  std::string to;      // empty when it returns to the state before
  std::string signal;  // as Script() writes it
  bool guarded = false;
  bool sells = false;
};

struct Node {
  Span span;
  std::string_view kind;
  std::string name;
  std::string to;  // of a GlobalTransition
  bool sells = false;
  std::vector<Exit> exits{};
};

// The script engine ignores case, spaces and quotes.
std::string Script(std::string_view text) {
  std::string out;
  for (const char c : text) {
    if (std::isspace(uint8_t(c)) || c == '"' || c == '\'') continue;
    out += char(std::tolower(uint8_t(c)));
  }
  return out;
}

bool Sells(std::string_view text, std::string_view flow) {
  const std::string script = Script(text);
  const auto calls = [&script](std::string_view call) { return script.find(call) != npos; };
  // gameflow_fsm pushes upsell_fsm for Exit Game, which asks to confirm there.
  return calls("buyfullversion(") || calls("uiscreen_push(upsell)") || calls("uiscreen_push(mainmenutrial") ||
         calls("uiscreen_push(pausemenu_demo)") || (flow != kPurchaseFlows[0] && calls("gameflowpush(upsell_fsm)"));
}

std::string Attribute(std::string_view tag, std::string_view name) {
  const std::string open = " " + std::string(name) + "=\"";
  const size_t at = tag.find(open);
  if (at == npos) return {};
  const size_t begin = at + open.size();
  return std::string(tag.substr(begin, tag.find('"', begin) - begin));
}

struct Tag {
  Span span;
  std::string_view kind;
  bool closed = false;  // has no content
};

std::optional<Tag> NextTag(std::string_view xml, size_t from, size_t to, std::span<const std::string_view> kinds) {
  for (size_t at = xml.find('<', from); at < to; at = xml.find('<', at + 1)) {
    for (const std::string_view kind : kinds) {
      const size_t after = at + 1 + kind.size();
      if (xml.substr(at + 1, kind.size()) != kind || after >= xml.size()) continue;
      if (xml[after] != '>' && xml[after] != '/' && !std::isspace(uint8_t(xml[after]))) continue;
      const size_t end = xml.find('>', after);
      if (end == npos) return Tag{{at, to}, kind, false};
      return Tag{{at, end + 1}, kind, xml[end - 1] == '/'};
    }
  }
  return std::nullopt;
}

constexpr std::string_view kNodeKinds[] = {"State", "ChoiceNode", "EmptyNode", "GlobalTransition"};
constexpr std::string_view kExitKinds[] = {"Transition"};

// Where the element that `tag` opens ends, or npos when it is not closed before `limit`.
size_t ElementEnd(std::string_view xml, const Tag& tag, size_t limit) {
  if (tag.closed) return tag.span.end;
  const std::string close = "</" + std::string(tag.kind) + ">";
  const size_t at = xml.find(close, tag.span.end);
  return at == npos || at + close.size() > limit ? npos : at + close.size();
}

bool ReadExits(std::string_view xml, const Tag& tag, std::string_view flow, Node& node) {
  std::string own;
  size_t at = tag.span.end;
  while (const auto exit = NextTag(xml, at, node.span.end, kExitKinds)) {
    const size_t end = ElementEnd(xml, *exit, node.span.end);
    if (end == npos) return false;
    own += xml.substr(at, exit->span.begin - at);
    const std::string_view text = xml.substr(exit->span.begin, end - exit->span.begin);
    node.exits.push_back({{exit->span.begin, end}, Attribute(text.substr(0, text.find('>')), "dst"),
                          Script(Child(text, "signal")), !Child(text, "guard").empty(), Sells(text, flow)});
    at = end;
  }
  own += xml.substr(at, node.span.end - at);
  node.sells = Sells(own, flow);
  return true;
}

// Nothing for a document that is cut short, nests its states or names two alike.
std::optional<std::vector<Node>> ReadNodes(std::string_view xml, std::string_view flow) {
  if (xml.find("</FSM>") == npos) return std::nullopt;
  std::vector<Node> nodes;
  std::set<std::string> names;
  size_t at = 0;
  while (const auto tag = NextTag(xml, at, xml.size(), kNodeKinds)) {
    const size_t end = ElementEnd(xml, *tag, xml.size());
    if (end == npos || NextTag(xml, tag->span.end, end, kNodeKinds)) return std::nullopt;
    const std::string_view open = xml.substr(tag->span.begin, tag->span.end - tag->span.begin);
    Node node{{tag->span.begin, end}, tag->kind, Attribute(open, "name"), Attribute(open, "dst")};
    if (!ReadExits(xml, *tag, flow, node)) return std::nullopt;
    if (node.kind != "GlobalTransition" && !names.insert(node.name).second) return std::nullopt;
    nodes.push_back(std::move(node));
    at = end;
  }
  return nodes;
}

// Taken in every game that runs here, all of which are licensed.
bool AlwaysTaken(const Exit& exit) {
  if (exit.guarded) return false;
  return exit.signal.empty() || exit.signal == "return1;" || exit.signal == "returntrue;" ||
         exit.signal == "isfullversion();" || exit.signal.starts_with("if(isfullversion()){return1;}") ||
         exit.signal.starts_with("if(isfullversion()andnotisps3()){returntrue;}");
}

// Taken by a button or a menu item, so a state without it only waits for another one.
bool WaitsForThePlayer(const Exit& exit) {
  return exit.signal.starts_with("isnewlypressed") ||
         (!exit.signal.empty() && !std::isdigit(uint8_t(exit.signal[0])) &&
          std::ranges::all_of(exit.signal, [](char c) { return std::isalnum(uint8_t(c)) || c == '_'; }));
}

class Offers {
 public:
  explicit Offers(const std::vector<Node>& nodes) : nodes_(nodes) {
    for (const Node& node : nodes) {
      if (node.kind == "GlobalTransition") continue;
      names_.insert(node.name);
      if (node.sells) closed_.insert(node.name);
    }
    while (CloseMore()) {}
  }

  bool Closed(const Node& node) const { return closed_.contains(node.name); }
  bool Leads(const Exit& exit) const { return exit.sells || exit.signal == "accept_unlockfullgame" || Leads(exit.to); }
  bool Leads(const std::string& to) const { return !to.empty() && (closed_.contains(to) || !names_.contains(to)); }

 private:
  // A state that could wait for ever without its offers is closed too.
  bool Strands(const Node& node) const {
    bool automatic = false, left = false, certain = false;
    for (const Exit& exit : node.exits) {
      const bool offer = Leads(exit);
      automatic |= offer && !WaitsForThePlayer(exit);
      left |= !offer;
      certain |= !offer && AlwaysTaken(exit);
    }
    if (!left) return !node.exits.empty();
    return automatic && (node.kind == "ChoiceNode" || !certain);
  }
  bool CloseMore() {
    const size_t before = closed_.size();
    for (const Node& node : nodes_) {
      if (node.kind != "GlobalTransition" && Strands(node)) closed_.insert(node.name);
    }
    return closed_.size() != before;
  }

  const std::vector<Node>& nodes_;
  std::set<std::string> names_, closed_;
};

// The transitions to erase; no list when the flow would lose its start or Exit Game, or cannot be read.
std::optional<std::vector<Span>> OfferTransitions(std::string_view xml, std::string_view flow) {
  const auto nodes = ReadNodes(xml, flow);
  std::vector<Span> out;
  if (!nodes) return Sells(xml, flow) ? std::nullopt : std::optional(out);
  const Offers offers(*nodes);
  for (const Node& node : *nodes) {
    if (node.kind == "GlobalTransition") {
      if (node.sells || offers.Leads(node.to)) out.push_back(node.span);
      continue;
    }
    if (offers.Closed(node)) {
      if (node.kind == "EmptyNode") return std::nullopt;
      continue;
    }
    for (const Exit& exit : node.exits) {
      if (!offers.Leads(exit)) continue;
      if (exit.signal == "accept_returntoarcade") return std::nullopt;
      out.push_back(exit.span);
    }
  }
  return out;
}

}  // namespace

std::string_view MenuFlowName(std::string_view head) {
  constexpr std::string_view kOpen = "<FSM", kName = " name=\"";
  head = head.substr(0, kMenuFlowHead);
  const size_t tag = head.find(kOpen);
  if (tag == npos) return {};
  const size_t at = head.find(kName, tag), begin = at + kName.size();
  const size_t end = at == npos ? npos : head.find('"', begin);
  return end == npos ? std::string_view("unnamed") : head.substr(begin, end - begin);
}

PurchaseRemoval RemovePurchaseStates(std::string& xml) {
  const std::string name(MenuFlowName(xml));
  if (name.empty()) return PurchaseRemoval::kNone;
  std::string edited = xml;
  const bool known = RemoveKnownStates(edited, name);
  if (!known) edited = xml;
  const std::optional<std::vector<Span>> offers = OfferTransitions(edited, name);
  if (!offers) return PurchaseRemoval::kUnsafeLayout;
  for (const Span& span : *offers | std::views::reverse) edited.erase(span.begin, span.end - span.begin);
  if (!known && offers->empty()) return PurchaseRemoval::kNone;
  xml = std::move(edited);
  return offers->empty() ? PurchaseRemoval::kRemoved : PurchaseRemoval::kCutOff;
}

}  // namespace ssf2t

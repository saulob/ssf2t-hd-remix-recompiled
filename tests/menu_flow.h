#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include "updater/third_party/miniz/miniz.h"

namespace ssf2t::test {

inline std::string Inflate(const std::vector<uint8_t>& archive, size_t at) {
  mz_stream stream{};
  stream.next_in = archive.data() + at;
  stream.avail_in = mz_uint32(std::min<size_t>(archive.size() - at, 8u << 20));
  if (mz_inflateInit(&stream) != MZ_OK) return {};
  std::string out;
  std::vector<uint8_t> chunk(1 << 16);
  int status = MZ_OK;
  while (status == MZ_OK) {
    stream.next_out = chunk.data();
    stream.avail_out = mz_uint32(chunk.size());
    status = mz_inflate(&stream, MZ_NO_FLUSH);
    out.append(reinterpret_cast<const char*>(chunk.data()), chunk.size() - stream.avail_out);
    if (out.size() >= 64 && out.substr(0, 256).find('<') == std::string::npos) break;
  }
  mz_inflateEnd(&stream);
  return status == MZ_STREAM_END ? out : std::string();
}

// The game's menu flow documents by name; empty without the asset archive.
inline std::map<std::string, std::string> FlowDocuments(const std::filesystem::path& archive) {
  // They sit together near the start of the archive.
  constexpr size_t kBegin = 0x1C00000, kEnd = 0x1D80000, kAlignment = 0x800;
  std::map<std::string, std::string> documents;
  std::ifstream in(archive, std::ios::binary);
  if (!in) return documents;
  std::vector<uint8_t> data(kEnd);
  in.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size()));
  if (size_t(in.gcount()) != data.size()) return documents;
  const std::regex name("<FSM name=\"(\\w+)\"");
  for (size_t at = kBegin; at + 2 < kEnd; at += kAlignment) {
    if (data[at] != 0x78) continue;
    const std::string text = Inflate(data, at);
    std::smatch match;
    const std::string head = text.substr(0, 512);
    if (std::regex_search(head, match, name)) documents[match[1]] = text;
  }
  return documents;
}

// Runs the documents' own scripts. Natives the menus decide with are supplied by the caller; any other call is
// cosmetic in an action and an error in a condition.
class MenuFlow {
 public:
  using Native = std::function<bool(const std::string& argument)>;

  explicit MenuFlow(const std::map<std::string, std::string>& documents) : documents_(documents) {}

  std::map<std::string, Native> natives;
  std::map<std::string, std::function<int()>> numbers;
  // Also takes the documents' global, choice and history transitions, as a walk through an error popup needs.
  bool engine_rules = false;

  std::string document() const { return stack_.empty() ? std::string() : stack_.back().document; }

  const std::vector<std::string>& visited() const { return visited_; }
  const std::vector<std::string>& calls() const { return calls_; }
  const std::string& error() const { return error_; }
  std::string state() const { return stack_.empty() ? std::string() : stack_.back().state; }

  bool Visited(const std::string& state) const {
    return std::find(visited_.begin(), visited_.end(), state) != visited_.end();
  }
  bool Called(const std::string& call) const { return std::find(calls_.begin(), calls_.end(), call) != calls_.end(); }

  void Start(const std::string& document, const std::string& state) {
    stack_.clear();
    visited_.clear();
    calls_.clear();
    error_.clear();
    stack_.push_back({document, state});
    visited_.push_back(state);
  }

  // A screen's own signal, such as accept_PlayerMatch; false when the state does not take it or a guard refuses.
  bool Send(const std::string& signal) {
    const State* state = Current();
    if (!state) return false;
    for (const Transition& transition : state->transitions) {
      if (transition.signal != signal) continue;
      if (!transition.guard.empty() && !Condition(transition.guard)) continue;
      Follow(transition);
      Settle();
      return true;
    }
    if (engine_rules) Settle();
    return false;
  }

  // Follows the transitions that need no user, entering pushed flows, until the menus wait.
  void Settle() {
    for (int step = 0; step < 64 && error_.empty(); ++step) {
      if (!pushed_.empty()) {
        const std::string document = pushed_;
        pushed_.clear();
        const std::string first = Initial(document);
        if (first.empty()) return;
        Enter(document, first, true);
        continue;
      }
      if (popped_) {
        popped_ = false;
        if (stack_.size() > 1) stack_.pop_back();
      }
      const State* state = Current();
      if (!state) return;
      if (engine_rules && !state->choice.empty()) {
        if (!Choose(*state)) return;
        continue;
      }
      bool moved = false;
      for (const Transition& transition : state->transitions) {
        if (transition.signal.find_first_of("(;") == std::string::npos) continue;
        if (!Condition(transition.signal)) continue;
        if (!transition.guard.empty() && !Condition(transition.guard)) continue;
        Follow(transition);
        moved = true;
        break;
      }
      if (!moved && engine_rules && pushed_.empty() && !popped_) moved = FollowGlobal();
      if (!moved && pushed_.empty() && !popped_) return;
    }
  }

 private:
  struct Transition {
    std::string to;
    std::string signal;
    std::string guard{};
    std::string action{};
    std::set<std::string> inhibited{};
  };
  struct State {
    std::string entry;
    std::string exit;
    std::vector<Transition> transitions;
    std::string choice;
  };
  struct Frame {
    std::string document;
    std::string state;
    std::string previous{};
  };

  static std::string Trim(const std::string& text) {
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
  }

  static std::string Element(const std::string& body, const std::string& tag) {
    const size_t open = body.find("<" + tag + ">");
    const size_t close = body.find("</" + tag + ">");
    if (open == std::string::npos || close == std::string::npos) return {};
    return Trim(body.substr(open + tag.size() + 2, close - open - tag.size() - 2));
  }

  static std::vector<Transition> ReadTransitions(const std::string& body) {
    static const std::regex exit("<Transition dst=\"(\\w+)\"[^>]*?(?:/>|>([\\s\\S]*?)</Transition>)");
    std::vector<Transition> out;
    for (std::sregex_iterator it(body.begin(), body.end(), exit), end; it != end; ++it) {
      const std::string inner = (*it)[2];
      out.push_back({(*it)[1], Element(inner, "signal"), Element(inner, "guard"), Element(inner, "action")});
    }
    return out;
  }

  const std::map<std::string, State>& States(const std::string& document) {
    auto [cached, added] = states_.try_emplace(document);
    if (!added) return cached->second;
    const auto found = documents_.find(document);
    if (found == documents_.end()) return cached->second;
    static const std::regex state("<(State|EmptyNode|ChoiceNode) name=\"(\\w+)\"[^>]*>([\\s\\S]*?)</\\1>");
    static const std::regex history("<Transition action=\"fsm_goto_prev_state\">([\\s\\S]*?)</Transition>");
    for (std::sregex_iterator it(found->second.begin(), found->second.end(), state), end; it != end; ++it) {
      const std::string body = (*it)[3];
      const std::string before = body.substr(0, body.find("<Transition"));
      State& read = cached->second[(*it)[2]];
      read = {Element(before, "entry"), Element(before, "exit"), ReadTransitions(body), Element(before, "choice")};
      std::smatch back;
      if (engine_rules && std::regex_search(body, back, history)) {
        read.transitions.push_back({"", Element(back[1], "signal")});
      }
    }
    ReadGlobals(document, found->second);
    return cached->second;
  }

  void ReadGlobals(const std::string& document, const std::string& text) {
    static const std::regex global("<GlobalTransition dst=\"(\\w+)\"[^>]*>([\\s\\S]*?)</GlobalTransition>");
    static const std::regex inhibit("<Inhibit>\\s*(\\w+)\\s*</Inhibit>");
    for (std::sregex_iterator it(text.begin(), text.end(), global), end; it != end; ++it) {
      const std::string inner = (*it)[2];
      Transition read{(*it)[1], Element(inner, "signal"), {}, Element(inner, "action")};
      for (std::sregex_iterator by(inner.begin(), inner.end(), inhibit); by != end; ++by) read.inhibited.insert((*by)[1]);
      globals_[document].push_back(std::move(read));
    }
  }

  bool Choose(const State& node) {
    const std::string taken = Condition(node.choice) ? "1" : "0";
    for (const Transition& transition : node.transitions) {
      if (transition.signal != taken) continue;
      Follow(transition);
      return true;
    }
    return false;
  }

  bool FollowGlobal() {
    const std::string current = stack_.back().state;
    for (const Transition& transition : globals_[stack_.back().document]) {
      if (transition.to == current || transition.inhibited.count(current) || !Condition(transition.signal)) continue;
      Follow(transition);
      return true;
    }
    return false;
  }

  std::string Initial(const std::string& document) {
    const auto& states = States(document);
    const auto initial = states.find("initial");
    if (initial == states.end() || initial->second.transitions.empty()) return {};
    return initial->second.transitions.front().to;
  }

  const State* Current() {
    if (stack_.empty()) return nullptr;
    const auto& states = States(stack_.back().document);
    const auto found = states.find(stack_.back().state);
    return found == states.end() ? nullptr : &found->second;
  }

  void Enter(const std::string& document, const std::string& state, bool push) {
    if (push) stack_.push_back({document, state});
    else stack_.back().state = state;
    visited_.push_back(state);
    if (const State* entered = Current()) Run(entered->entry, false);
  }

  void Follow(const Transition& transition) {
    if (const State* left = Current()) Run(left->exit, false);
    if (!transition.action.empty()) Run(transition.action, false);
    Frame& frame = stack_.back();
    const std::string to = transition.to.empty() ? frame.previous : transition.to;
    const State* leaving = Current();
    if (leaving && leaving->choice.empty()) frame.previous = frame.state;
    Enter(frame.document, to, false);
  }

  // The value a script gives as a condition: what it returns, else its last statement's.
  bool Condition(const std::string& script) { return Run(script, true); }

  bool Run(const std::string& script, bool condition) {
    Parser parser{Tokens(script)};
    bool value = false;
    Statements(parser, condition, true, value);
    return value;
  }

  struct Parser {
    std::vector<std::string> tokens;
    size_t at = 0;
    bool done = false;
    const std::string& Peek() const {
      static const std::string none;
      return at < tokens.size() ? tokens[at] : none;
    }
    std::string Next() { return at < tokens.size() ? tokens[at++] : std::string(); }
  };

  static std::vector<std::string> Tokens(const std::string& script) {
    std::vector<std::string> out;
    for (size_t i = 0; i < script.size();) {
      const char c = script[i];
      if (std::isspace(static_cast<unsigned char>(c))) {
        ++i;
      } else if (script.compare(i, 2, "/*") == 0) {
        const size_t end = script.find("*/", i + 2);
        i = end == std::string::npos ? script.size() : end + 2;
      } else if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.') {
        size_t end = i;
        while (end < script.size() && (std::isalnum(static_cast<unsigned char>(script[end])) || script[end] == '_' ||
                                       script[end] == '-' || script[end] == '.')) {
          ++end;
        }
        out.push_back(script.substr(i, end - i));
        i = end;
      } else {
        out.push_back(std::string(1, c));
        ++i;
      }
    }
    return out;
  }

  // In a condition, an unknown call whose value could decide it is an error; calls made inside blocks are not.
  void Statements(Parser& p, bool condition, bool live, bool& value, bool nested = false) {
    while (p.at < p.tokens.size() && p.Peek() != "}" && error_.empty()) {
      const bool run = live && !p.done;
      if (p.Peek() == "if") {
        If(p, condition, run, value);
      } else if (p.Peek() == "return") {
        p.Next();
        const bool result = Expression(p, condition, run);
        if (p.Peek() == ";") p.Next();
        if (run) {
          value = result;
          p.done = true;
        }
      } else {
        const bool result = Expression(p, condition && !nested, run);
        if (p.Peek() == ";") p.Next();
        if (run && !p.done && !nested) value = result;
      }
    }
  }

  void If(Parser& p, bool condition, bool live, bool& value) {
    p.Next();
    const bool test = Expression(p, condition, live);
    Block(p, condition, live && test, value);
    if (p.Peek() != "else") return;
    p.Next();
    if (p.Peek() == "if") If(p, condition, live && !test, value);
    else Block(p, condition, live && !test, value);
  }

  void Block(Parser& p, bool condition, bool live, bool& value) {
    if (p.Next() != "{") return Fail("expected a block");
    Statements(p, condition, live, value, true);
    p.Next();
  }

  bool Expression(Parser& p, bool condition, bool live) {
    bool value = Conjunction(p, condition, live);
    while (p.Peek() == "or") {
      p.Next();
      const bool right = Conjunction(p, condition, live && !value);
      value = value || right;
    }
    return value;
  }

  bool Conjunction(Parser& p, bool condition, bool live) {
    bool value = Comparison(p, condition, live);
    while (p.Peek() == "and") {
      p.Next();
      const bool right = Comparison(p, condition, live && value);
      value = value && right;
    }
    return value;
  }

  bool Comparison(Parser& p, bool condition, bool live) {
    if (p.Peek() == "not") {
      p.Next();
      return !Comparison(p, condition, live);
    }
    std::string left;
    const bool value = Primary(p, condition, live, left);
    if (p.Peek() == "lt") {
      p.Next();
      std::string limit;
      Primary(p, condition, live, limit);
      return std::atoi(left.c_str()) < std::atoi(limit.c_str());
    }
    if (p.Peek() != "eq" && p.Peek() != "ne") return value;
    const bool equal = p.Next() == "eq";
    std::string right;
    Primary(p, condition, live, right);
    return (left == right) == equal;
  }

  bool Primary(Parser& p, bool condition, bool live, std::string& text) {
    if (p.Peek() == "(") {
      p.Next();
      const bool value = Expression(p, condition, live);
      p.Next();
      return value;
    }
    const std::string name = p.Next();
    text = name;
    if (p.Peek() != "(") return name == "true" || (name != "false" && name != "0" && !name.empty());
    p.Next();
    std::string argument;
    for (int depth = 1; p.at < p.tokens.size();) {
      const std::string token = p.Next();
      if (token == "(") ++depth;
      if (token == ")" && --depth == 0) break;
      argument += token;
    }
    text = name + "()";
    if (!live) return false;
    calls_.push_back(name + "(" + argument + ")");
    if (name == "GameFlowPush") pushed_ = argument;
    if (name == "GameFlowPop") popped_ = true;
    if (const auto number = numbers.find(name); number != numbers.end()) {
      const int result = number->second();
      text = std::to_string(result);
      return result != 0;
    }
    const auto native = natives.find(name);
    if (native != natives.end()) return native->second(argument);
    if (condition) Fail("unmodelled condition " + name);
    return false;
  }

  void Fail(const std::string& why) {
    if (error_.empty()) error_ = why;
  }

  const std::map<std::string, std::string>& documents_;
  std::map<std::string, std::map<std::string, State>> states_;
  std::map<std::string, std::vector<Transition>> globals_;
  std::vector<Frame> stack_;
  std::vector<std::string> visited_;
  std::vector<std::string> calls_;
  std::string pushed_;
  std::string error_;
  bool popped_ = false;
};

}  // namespace ssf2t::test

// Each guest address the port uses names the same code or data in both recompiled images: the generated bodies are
// compared instruction by instruction, and the addresses in them have to correspond.
//
//   ssf2t_hook_equivalence_tests [--case=hooks|functions|sites|data | --defect=<name in kDefects>]
//
// A defect run changes one address in memory and passes only if exactly that change is reported.
// Exits 77 when generated\<v> is not on this machine.

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "parity_scan.h"
#include "player_match_lobby.h"

namespace {

using namespace parity;

constexpr int kFixtureMissing = 77;

// Functions the Title Update changed, with how many instructions only one image has. What the port needs is in both.
struct ReviewedChange {
  uint32_t base;
  uint32_t update;
  size_t base_only;
  size_t update_only;
  const char* reason;
};
constexpr ReviewedChange kReviewedChanges[] = {
    {0x8223DF78, 0x8223E0A8, 1, 1, "source line number passed with a file name"},
    {0x82240F78, 0x822410A8, 52, 0, "select input of a side; the hook only marks the screen as live"},
    {0x823C33C8, 0x823C3970, 13, 13, "match record of 616 instead of 608 bytes (Results::kRecordBytes)"},
    {0x823CE430, 0x823CEA10, 1, 1, "source line number passed with a file name"},
    {0x82181AA8, 0x82181AB8, 0, 4, "one more flag before a frame is skipped"},
    {0x8241CC48, 0x8241D320, 1, 1, "position of the net active byte in its block (Netplay::kNetActive)"},
    {0x8223DEA8, 0x8223DFD0, 0, 2, "one more call when the fight ends; used as a state pointer and a fingerprint"},
    {0x822392F0, 0x82239418, 1, 1, "source line number passed with a file name"},
    {0x823B5290, 0x823B52C0, 2, 1, "stage sound mask (src/sound_voices_hook.cpp)"},
    {0x823D4AF0, 0x823D51C0, 4, 2, "stage sound mask (src/sound_voices_hook.cpp)"},
};

// Small functions with twins of the same instructions: what each one leads to says which of them it is.
struct Role {
  const char* what;
  uint32_t base;
  uint32_t update;
  const char* body;
  const char* import;  // the system function it enters, or null when it enters one of the game's
  uint32_t reaches;    // then: the size of a function that one calls and its twin does not
};
constexpr Role kRoles[] = {
    {"text variable gamertag2HUD", 0x823D40A0, 0x823D4768,
     "mflr r12;stw r12,-8(r1);stwu r1,-96(r1);stw r3,116(r1);lwz r3,116(r1);bl CODE;"
     "addi r1,r1,96;lwz r12,-8(r1);mtlr r12;blr;",
     nullptr, 204},
    {"XNetGetConnectStatus", 0x839C1D78, 0x839C24D8, "mr r4,r3;li r3,1;b CODE;",
     "__imp__NetDll_XNetGetConnectStatus", 0},
};

struct Instruction {
  uint32_t address = 0;
  std::string shape;
  uint32_t target = 0;  // the guest address it names outside its own function, or 0
};

struct Function {
  uint64_t hash = 1469598103934665603ull;
  uint32_t count = 0;
  std::vector<std::pair<uint32_t, uint32_t>> targets;  // instruction index, address
};

struct Image {
  Image(const char* name, const char* symbols, const char* directory)
      : label(name), prefix(symbols), folder(Root() / directory) {}

  const char* label;
  std::string prefix;
  fs::path folder;
  std::vector<uint32_t> starts;
  std::map<uint32_t, Function> functions;
  std::map<uint32_t, std::vector<Instruction>> bodies;  // of the wanted functions
  std::unordered_map<uint64_t, int> copies;
  std::map<uint32_t, std::string> imports;

  const Function* Find(uint32_t start) const {
    const auto found = functions.find(start);
    return found == functions.end() ? nullptr : &found->second;
  }
  uint32_t Owner(uint32_t address) const {
    const auto next = std::upper_bound(starts.begin(), starts.end(), address);
    return next == starts.begin() ? 0 : *std::prev(next);
  }
  bool IsStart(uint32_t address) const { return Owner(address) == address && address != 0; }
  bool InCode(uint32_t address) const { return address >= starts.front() && address <= starts.back(); }
};

template <typename T>
std::optional<T> Number(std::string_view text, int base = 10) {
  T value{};
  const auto result = std::from_chars(text.data(), text.data() + text.size(), value, base);
  if (result.ec != std::errc() || result.ptr != text.data() + text.size()) return std::nullopt;
  return value;
}

std::optional<uint32_t> Register(std::string_view text) {
  if (text.size() < 2 || text[0] != 'r') return std::nullopt;
  const auto number = Number<uint32_t>(text.substr(1));
  return number && *number < 32 ? number : std::nullopt;
}

class Normalizer {
 public:
  Normalizer(uint32_t start, uint32_t end) : start_(start), end_(end) {}

  // Writes the instruction without what a relink moves, and returns the address it names, or 0.
  uint32_t Run(std::string_view text, std::string& shape) {
    shape.assign(text);
    const size_t space = text.find(' ');
    const std::string_view op = text.substr(0, space);
    const std::string_view rest = space == std::string_view::npos ? std::string_view() : text.substr(space + 1);
    const std::string_view first = rest.substr(0, rest.find(','));
    const size_t comma = rest.rfind(',');
    const std::string_view last = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 1);
    uint32_t target = 0;

    const size_t hex = op.starts_with('b') ? text.find("0x") : std::string_view::npos;
    if (hex != std::string_view::npos) {
      const uint32_t to = Number<uint32_t>(text.substr(hex + 2), 16).value_or(0);
      shape.resize(hex);
      if (to >= start_ && to < end_) {
        shape += '+' + std::to_string((to - start_) / 4);
      } else {
        shape += "CODE";
        target = to;
      }
    } else if (op == "lis") {
      const uint32_t value = uint32_t(Number<int32_t>(last).value_or(0)) << 16;
      if (const auto to = Register(first)) {
        high_[*to] = IsGuestAddress(value) ? value : 0;
        if (high_[*to]) shape = "lis " + std::string(first) + ",HIGH";
      }
    } else {
      if (op == "addi") {
        const size_t from = first.size() + 1;
        const auto source = Register(rest.substr(from, comma > from ? comma - from : 0));
        if (source && high_[*source]) target = Join(*source, last);
        if (target) shape = "addi " + std::string(rest.substr(0, comma)) + ",LOW";
      } else if (last.ends_with(')')) {
        const size_t open = last.find('(');
        const auto source = Register(last.substr(open + 1, last.size() - open - 2));
        if (source && high_[*source]) target = Join(*source, last.substr(0, open));
        if (target) {
          shape = std::string(text.substr(0, space + 1 + comma)) + ",LOW" + std::string(last.substr(open));
        }
      }
      const auto written = Register(first);
      if (written && !op.starts_with("st") && !op.starts_with("cmp")) high_[*written] = 0;
    }
    if (op == "bl" || op == "bctrl") std::fill_n(high_.begin(), 13, 0u);
    return target;
  }

 private:
  uint32_t Join(uint32_t source, std::string_view low) const {
    const uint32_t address = high_[source] + uint32_t(Number<int32_t>(low).value_or(0));
    return IsGuestAddress(address) ? address : 0;
  }

  uint32_t start_;
  uint32_t end_;
  std::array<uint32_t, 32> high_{};
};

std::map<uint32_t, std::string> LoadImports(const std::string& table, const std::string& prefix) {
  std::map<uint32_t, std::string> imports;
  const std::string marker = ", __imp__";
  for (size_t at = table.find(marker); at != std::string::npos; at = table.find(marker, at + 1)) {
    if (at < 10 || table.compare(at - 10, 2, "0x") != 0) continue;
    const auto address = Number<uint32_t>(std::string_view(table).substr(at - 8, 8), 16);
    const std::string name = table.substr(at + 2, table.find_first_of(" }", at + 2) - at - 2);
    if (address && !name.starts_with("__imp__" + prefix)) imports[*address] = name;
  }
  return imports;
}

bool HasGeneratedCode(Image& image) {
  const fs::path init = image.folder / "ssf2t_hd_remix_init.cpp";
  if (!fs::exists(init)) return false;
  image.starts = LoadGeneratedFunctions(init, image.prefix);
  image.imports = LoadImports(ReadText(init), image.prefix);
  return image.starts.size() > 10000;
}

// The generator drops dead code after a jump, so a label sets the address again.
void LoadBodies(Image& image, const std::set<uint32_t>& wanted) {
  const std::string define = "DEFINE_REX_FUNC(" + image.prefix + "sub_";
  std::string shape;
  for (const auto& entry : fs::directory_iterator(image.folder)) {
    const std::string name = entry.path().filename().string();
    if (name.find("_recomp.") == std::string::npos || !name.ends_with(".cpp")) continue;
    const std::string text = ReadText(entry.path());
    Function* function = nullptr;
    std::vector<Instruction>* body = nullptr;
    std::optional<Normalizer> normalizer;
    uint32_t at = 0;
    for (size_t line = 0; line < text.size();) {
      const size_t end = std::min(text.find('\n', line), text.size());
      const std::string_view view(text.data() + line, end - line);
      line = end + 1;
      if (view.starts_with("DEFINE_REX_FUNC(")) {
        function = nullptr;
        if (!view.starts_with(define)) continue;
        at = Number<uint32_t>(view.substr(define.size(), 8), 16).value_or(0);
        const auto next = std::upper_bound(image.starts.begin(), image.starts.end(), at);
        normalizer.emplace(at, next == image.starts.end() ? at + 4 : *next);
        function = &image.functions[at];
        body = wanted.contains(at) ? &image.bodies[at] : nullptr;
      } else if (!function) {
        continue;
      } else if (view.starts_with("loc_")) {
        at = Number<uint32_t>(view.substr(4, 8), 16).value_or(at);
      } else if (view.starts_with("\t// ")) {
        std::string_view instruction = view.substr(4);
        while (instruction.ends_with(' ')) instruction.remove_suffix(1);
        const uint32_t target = normalizer->Run(instruction, shape);
        for (const char c : shape) function->hash = (function->hash ^ uint8_t(c)) * 1099511628211ull;
        function->hash = (function->hash ^ '\n') * 1099511628211ull;
        if (target) function->targets.emplace_back(function->count, target);
        if (body) body->push_back({at, shape, target});
        ++function->count;
        at += 4;
      }
    }
  }
  for (const auto& [start, function] : image.functions) ++image.copies[function.hash];
}

struct Item {
  std::string what;
  uint32_t base = 0;
  uint32_t update = 0;
};

struct Defect {
  std::string_view name;
  const char* caught[2];  // the only reports it may cause
};
constexpr Defect kDefects[] = {
    {"missing_base", {"missing in Base013: 0x839A1C10"}},
    {"missing_tu", {"missing in TU023: 0x839A14B8"}},
    {"shifted_address", {"not a function: 0x839A14B8"}},
    {"other_function", {"other body: 0x839A14B8"}},
    {"twin_function", {"other references: 0x839C1D48"}},
    {"shifted_site", {"other instruction: 0x82238C28"}},
    {"shifted_data", {"other data: 0x83C27380"}},
    {"name_twin", {"other references: 0x823D40A0", "role not hooked: 0x823D40A0"}},
    {"status_twin", {"other references: 0x839C1D78", "role not hooked: 0x839C1D78"}},
    {"status_shifted", {"not a function: 0x839C1D78", "role not hooked: 0x839C1D78"}},
    {"role_moved_in_both", {"other role: 0x823D4078"}},
};

std::string_view g_defect;
std::set<std::string> g_reports;
int g_checks = 0;

void Report(const char* kind, uint32_t address, const std::string& detail) {
  const std::string report = std::string(kind) + ": " + Hex(address);
  if (g_reports.insert(report).second) std::printf("  %s %s\n", report.c_str(), detail.c_str());
}

std::vector<uint32_t> Symbols(const std::string& text, const std::string& prefix) {
  std::vector<uint32_t> found;
  const std::string marker = prefix + "sub_";
  for (size_t at = text.find(marker); at != std::string::npos; at = text.find(marker, at + 1)) {
    const auto address = Number<uint32_t>(std::string_view(text).substr(at + marker.size(), 8), 16);
    if (address) found.push_back(*address);
  }
  return found;
}

std::vector<uint32_t> GuestAddresses(const std::string& value) {
  std::vector<uint32_t> found;
  for (size_t at = value.find("0x"); at != std::string::npos; at = value.find("0x", at + 1)) {
    const auto address = Number<uint32_t>(std::string_view(value).substr(at + 2, 8), 16);
    if (address && IsGuestAddress(*address)) found.push_back(*address);
  }
  return found;
}

class Pairs {
 public:
  void Add(const std::string& what, uint32_t base, uint32_t update) {
    if (seen_.emplace(base, update).second) items_.push_back({what, base, update});
  }
  void AddAll(const std::string& what, const std::vector<uint32_t>& base, const std::vector<uint32_t>& update) {
    ++g_checks;
    if (base.size() != update.size()) {
      Report("uneven", base.empty() ? update.front() : base.front(), what + " names more addresses in one build");
      return;
    }
    for (size_t i = 0; i < base.size(); ++i) Add(what, base[i], update[i]);
  }
  void AddHook(const std::string& what, uint32_t base, uint32_t update) {
    hooks_.emplace(base, update);
    Add(what, base, update);
  }
  bool Hooked(uint32_t base, uint32_t update) const { return hooks_.contains({base, update}); }
  std::vector<Item>& items() { return items_; }

 private:
  std::vector<Item> items_;
  std::set<std::pair<uint32_t, uint32_t>> seen_;
  std::set<std::pair<uint32_t, uint32_t>> hooks_;
};

void CollectHooks(Pairs& pairs) {
  std::map<std::string, std::array<std::vector<Hook>, 2>> groups;
  for (Hook& hook : FindHooks()) {
    if (hook.address == 0x839A14B8 && g_defect == "missing_base") continue;
    if (hook.address == 0x839A1C10) {
      if (g_defect == "missing_tu") continue;
      if (g_defect == "shifted_address") hook.address += 4;
      if (g_defect == "other_function") hook.address = 0x8224EDA0;
    }
    if (hook.address == 0x839C24A8 && g_defect == "twin_function") hook.address = 0x839C2648;
    if (hook.address == 0x823D4768 && g_defect == "name_twin") hook.address = 0x823D4740;
    if (hook.address == 0x839C24D8 && g_defect == "status_twin") hook.address = 0x839C2568;
    if (hook.address == 0x839C24D8 && g_defect == "status_shifted") hook.address += 4;
    groups[hook.file + "|" + hook.body][hook.update].push_back(hook);
  }
  size_t count = 0;
  for (const auto& [key, group] : groups) {
    const auto& [base, update] = group;
    const size_t both = std::min(base.size(), update.size());
    for (size_t i = both; i < base.size(); ++i) Report("missing in TU023", base[i].address, base[i].file);
    for (size_t i = both; i < update.size(); ++i) Report("missing in Base013", update[i].address, update[i].file);
    g_checks += int(std::max(base.size(), update.size()));
    count += both;
    if (!both) continue;
    const std::string text = ReadText(Root() / base[0].file);
    for (size_t i = 0; i < both; ++i) {
      const std::string what = "hook in " + base[i].file;
      pairs.AddHook(what, base[i].address, update[i].address);
      std::vector<uint32_t> called[2];
      for (const Hook* hook : {&base[i], &update[i]}) {
        if (text.compare(hook->offset, 13, "REX_HOOK_RAW(") != 0) continue;
        const size_t open = text.find('{', hook->offset);
        for (const uint32_t symbol : Symbols(text.substr(open, MatchingBrace(text, open) - open), hook->build() + "_")) {
          called[hook->update].push_back(symbol);
        }
      }
      pairs.AddAll("called by a " + what, called[0], called[1]);
    }
  }
  ++g_checks;
  if (count < 160) Report("hooks not recognised", uint32_t(count), "pairs found, fewer than the port has");
  std::printf("  %zu hooks paired\n", count);
}

void CollectTraits(Pairs& pairs) {
  for (const TraitsPair& pair : FindTraitsPairs()) {
    const std::string text = ReadText(Root() / pair.base.file);
    ++g_checks;
    if (!pair.has_update) {
      Report("missing in TU023", 0, pair.base.file + " " + pair.base.name);
      continue;
    }
    pairs.AddAll(pair.base.name, Symbols(*StructBody(text, pair.base.name), "base013_"),
                 Symbols(*StructBody(text, pair.update.name), "tu023_"));
    for (const auto& [name, member] : pair.base.members) {
      const auto other = pair.update.members.find(name);
      if (name.ends_with("Words") || other == pair.update.members.end()) continue;
      const std::string what = pair.base.name + "::" + name;
      pairs.AddAll(what, GuestAddresses(member.value), GuestAddresses(other->second.value));
    }
  }
  for (const ssf2t::LobbyFatalSite& site : ssf2t::kLobbyFatalSites) pairs.Add(site.reason, site.base013, site.tu023);
}

// What each address of Base013 is in TU023, from the instructions of the functions both images have once.
class References {
 public:
  References(const Image& base, const Image& update) {
    std::unordered_map<uint64_t, uint32_t> by_hash;
    for (const auto& [start, function] : update.functions) {
      if (update.copies.at(function.hash) == 1) by_hash[function.hash] = start;
    }
    for (const auto& [start, function] : base.functions) {
      const auto same = by_hash.find(function.hash);
      if (same == by_hash.end() || base.copies.at(function.hash) != 1) continue;
      const auto& targets = update.functions.at(same->second).targets;
      for (size_t i = 0; i < std::min(function.targets.size(), targets.size()); ++i) {
        known_[function.targets[i].second].insert(targets[i].second);
      }
    }
  }
  void Learn(const std::vector<Instruction>& base, const std::vector<Instruction>& update) {
    if (base.size() != update.size()) return;
    for (size_t i = 0; i < base.size(); ++i) {
      if (!base[i].target || !update[i].target || base[i].shape != update[i].shape) continue;
      known_[base[i].target].insert(update[i].target);
    }
  }
  bool Knows(uint32_t base) const { return known_.contains(base); }
  bool Agrees(uint32_t base, uint32_t update) const {
    const auto found = known_.find(base);
    return found == known_.end() || found->second.contains(update);
  }
  bool MovedWithNeighbours(uint32_t base, uint32_t update) const {
    const auto above = known_.upper_bound(base);
    if (above == known_.begin() || above == known_.end()) return false;
    const auto moved = [&](const auto& entry) {
      return entry.second.size() == 1 && *entry.second.begin() - entry.first == update - base;
    };
    return moved(*above) && moved(*std::prev(above));
  }
  size_t size() const { return known_.size(); }

 private:
  std::map<uint32_t, std::set<uint32_t>> known_;
};

size_t OnlyInFirst(const std::vector<Instruction>& first, const std::vector<Instruction>& second) {
  std::map<std::string, int> count;
  const auto plain = [](const std::string& shape) {
    const size_t jump = shape.starts_with('b') ? shape.rfind('+') : std::string::npos;
    return jump == std::string::npos ? shape : shape.substr(0, jump);
  };
  for (const Instruction& instruction : first) ++count[plain(instruction.shape)];
  for (const Instruction& instruction : second) --count[plain(instruction.shape)];
  size_t only = 0;
  for (const auto& [shape, left] : count) only += left > 0 ? size_t(left) : 0;
  return only;
}

bool SameShapes(const std::vector<Instruction>& a, const std::vector<Instruction>& b) {
  return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                    [](const Instruction& x, const Instruction& y) { return x.shape == y.shape; });
}

const ReviewedChange* Reviewed(uint32_t base, uint32_t update) {
  const auto found = std::find_if(std::begin(kReviewedChanges), std::end(kReviewedChanges),
                                  [&](const ReviewedChange& c) { return c.base == base && c.update == update; });
  return found == std::end(kReviewedChanges) ? nullptr : found;
}

// Whether two addresses are the same thing in both images, by what they lead to where the instructions are not enough.
bool Corresponds(uint32_t a, uint32_t b, const Image& base, const Image& update, const References& references,
                 int depth) {
  if (references.Knows(a)) return references.Agrees(a, b);
  const auto imported = base.imports.find(a), other = update.imports.find(b);
  if (imported != base.imports.end() || other != update.imports.end()) {
    return imported != base.imports.end() && other != update.imports.end() && imported->second == other->second;
  }
  const Function* first = base.Find(a);
  const Function* second = update.Find(b);
  if (!first && !second) return !base.InCode(a) && !update.InCode(b);
  if (!first || !second || first->hash != second->hash || first->targets.size() != second->targets.size()) return false;
  if (base.copies.at(first->hash) == 1 && update.copies.at(second->hash) == 1) return true;
  if (depth == 0 || first->targets.empty()) return false;
  for (size_t i = 0; i < first->targets.size(); ++i) {
    const uint32_t x = first->targets[i].second, y = second->targets[i].second;
    if (!Corresponds(x, y, base, update, references, depth - 1)) return false;
  }
  return true;
}

bool HasRole(const Role& role, uint32_t address, const Image& image) {
  const auto body = image.bodies.find(address);
  if (body == image.bodies.end()) return false;
  std::string shapes;
  uint32_t entered = 0;
  for (const Instruction& instruction : body->second) {
    shapes += instruction.shape + ';';
    if (instruction.target) entered = instruction.target;
  }
  if (shapes != role.body) return false;
  if (role.import) {
    const auto import = image.imports.find(entered);
    return import != image.imports.end() && import->second == role.import;
  }
  const Function* callee = image.Find(entered);
  return callee && std::any_of(callee->targets.begin(), callee->targets.end(), [&](const auto& target) {
           const Function* called = image.Find(target.second);
           return called && called->count == role.reaches;
         });
}

void CheckRole(const Role& role, const Pairs& pairs, const Image& base, const Image& update) {
  const std::string where = std::string("(") + role.what + ") and TU023 " + Hex(role.update);
  if (!pairs.Hooked(role.base, role.update)) Report("role not hooked", role.base, where);
  if (!HasRole(role, role.base, base) || !HasRole(role, role.update, update)) Report("other role", role.base, where);
}

void CheckFunction(const Item& item, const Image& base, const Image& update, const References& references,
                   std::array<int, 2>& counts) {
  const std::string where = "(" + item.what + ") and TU023 " + Hex(item.update);
  if (!base.IsStart(item.base) || !update.IsStart(item.update)) return Report("not a function", item.base, where);
  const auto& a = base.bodies.at(item.base);
  const auto& b = update.bodies.at(item.update);
  if (!SameShapes(a, b)) {
    const ReviewedChange* change = Reviewed(item.base, item.update);
    const size_t base_only = OnlyInFirst(a, b), update_only = OnlyInFirst(b, a);
    if (!change || change->base_only != base_only || change->update_only != update_only) {
      return Report("other body", item.base, where + ": " + std::to_string(base_only) + " and " +
                                                 std::to_string(update_only) + " instructions of its own");
    }
    ++counts[1];
    std::printf("  reviewed %s %s: %s\n", Hex(item.base).c_str(), Hex(item.update).c_str(), change->reason);
  } else {
    ++counts[0];
  }
  bool proved = references.Knows(item.base) || update.copies.at(update.functions.at(item.update).hash) == 1;
  bool agrees = references.Agrees(item.base, item.update);
  for (size_t i = 0; agrees && SameShapes(a, b) && i < a.size(); ++i) {
    if (!a[i].target) continue;
    proved |= references.Knows(a[i].target);
    agrees = references.Agrees(a[i].target, b[i].target);
  }
  if (!agrees || !(proved || Corresponds(item.base, item.update, base, update, references, 2))) {
    Report("other references", item.base, where + " have the same instructions but are not the same function");
  }
}

void CheckSite(const Item& item, const Image& base, const Image& update) {
  const auto find = [](const std::vector<Instruction>& body, uint32_t address) {
    size_t at = 0;
    while (at < body.size() && body[at].address != address) ++at;
    return at;
  };
  const auto& a = base.bodies.at(base.Owner(item.base));
  const auto& b = update.bodies.at(update.Owner(item.update));
  const size_t i = find(a, item.base), j = find(b, item.update);
  const bool same = i > 0 && j > 0 && i < a.size() && j < b.size() && a[i].shape == b[j].shape &&
                    a[i - 1].shape == b[j - 1].shape && (!SameShapes(a, b) || i == j);
  if (!same) Report("other instruction", item.base, "(" + item.what + ") and TU023 " + Hex(item.update));
}

void CheckData(const Item& item, const References& references) {
  const bool same = references.Knows(item.base) ? references.Agrees(item.base, item.update)
                                                : references.MovedWithNeighbours(item.base, item.update);
  if (!same) Report("other data", item.base, "(" + item.what + ") and TU023 " + Hex(item.update));
}

int Run(std::string_view only) {
  Image base("Base013", "base013_", "generated/base");
  Image update("TU023", "tu023_", "generated/tu");
  for (Image* image : {&base, &update}) {
    if (HasGeneratedCode(*image)) continue;
    std::printf("the generated %s code is not on this machine, not run\n", image->label);
    return kFixtureMissing;
  }
  Pairs pairs;
  CollectHooks(pairs);
  if (only != "hooks") {
    CollectTraits(pairs);
    for (Item& item : pairs.items()) {
      if (g_defect == "shifted_site" && item.base == 0x82238C28) item.update += 4;
      if (g_defect == "shifted_data" && item.base == 0x83C27380) item.update += 4;
    }
    std::set<uint32_t> wanted[2];
    for (const Item& item : pairs.items()) {
      wanted[0].insert(base.Owner(item.base));
      wanted[1].insert(update.Owner(item.update));
    }
    std::vector<Role> roles(std::begin(kRoles), std::end(kRoles));
    if (g_defect == "role_moved_in_both") {
      roles[0].base = 0x823D4078;
      roles[0].update = 0x823D4740;
    }
    for (const Role& role : roles) {
      wanted[0].insert(role.base);
      wanted[1].insert(role.update);
    }
    LoadBodies(base, wanted[0]);
    LoadBodies(update, wanted[1]);
    References references(base, update);
    for (const ReviewedChange& change : kReviewedChanges) {
      const auto a = base.bodies.find(change.base);
      const auto b = update.bodies.find(change.update);
      ++g_checks;
      if (a == base.bodies.end() || b == update.bodies.end()) {
        Report("reviewed but unused", change.base, change.reason);
      } else {
        references.Learn(a->second, b->second);
      }
    }
    if (only == "all" || only == "functions") {
      for (const Role& role : roles) {
        ++g_checks;
        CheckRole(role, pairs, base, update);
      }
    }
    std::array<int, 2> functions{};
    int sites = 0, data = 0;
    for (const Item& item : pairs.items()) {
      const bool code = base.InCode(item.base);
      const bool start = code && (base.IsStart(item.base) || update.IsStart(item.update));
      if (only != "all" && only != (start ? "functions" : code ? "sites" : "data")) continue;
      ++g_checks;
      if (start) {
        CheckFunction(item, base, update, references, functions);
      } else if (code) {
        ++sites;
        CheckSite(item, base, update);
      } else {
        ++data;
        CheckData(item, references);
      }
    }
    std::printf("  %d functions equal, %d with a reviewed change, %d code sites, %d data addresses, %zu known references\n",
                functions[0], functions[1], sites, data, references.size());
  }
  std::printf("%d checks, %zu failures\n", g_checks, g_reports.size());
  return g_reports.empty() ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string option = argc > 1 ? argv[1] : "--case=all";
  if (argc <= 2 && option.starts_with("--case=")) {
    const std::string name = option.substr(7);
    for (const std::string_view known : {"all", "hooks", "functions", "sites", "data"}) {
      if (name == known) return Run(known);
    }
  }
  for (const Defect& defect : kDefects) {
    if (argc != 2 || option != "--defect=" + std::string(defect.name)) continue;
    g_defect = defect.name;
    const int status = Run("all");
    if (status == kFixtureMissing) return status;
    std::set<std::string> expected;
    for (const char* report : defect.caught) {
      if (report) expected.insert(report);
    }
    const bool caught = g_reports == expected;
    std::printf("%s\n", caught ? "the defect is detected" : "the defect was not detected exactly");
    return caught ? 0 : 1;
  }
  std::printf("usage: %s [--case=all|hooks|functions|sites|data | --defect=<name>], where <name> is one of:\n", argv[0]);
  for (const Defect& defect : kDefects) std::printf("  %s\n", std::string(defect.name).c_str());
  return 2;
}

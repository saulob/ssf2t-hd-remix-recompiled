// The runtime's key binds (src/base/key_chord.cpp) with the keys ReXGlue 0.16 reports: the exact Shift, Ctrl or Alt that was
// pressed. A bind such as Shift takes both sides, and a chord fires only with its own modifiers. No window, no keyboard.

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#include <rex/bit.h>
#include <rex/input_keys.h>
#include <rex/string/text.h>

#include "sdk_component.h"

// Their own names keep these functions apart from the ones in the runtime library the test links.
#define GetKeyModifier TestedGetKeyModifier
#define MatchesKey TestedMatchesKey
#define ChordModifiersMatch TestedChordModifiersMatch
#define ParseKeyChord TestedParseKeyChord
#define ParseKeyChordList TestedParseKeyChordList
#define KeyChordToString TestedKeyChordToString
#include "base/key_chord.cpp"

using rex::KeyModifiers;
using rex::VirtualKey;
using ssf2t::test::Check;

namespace {

constexpr char kBothSides[] = "a bind to Shift, Ctrl or Alt takes the key of either side";
constexpr char kOneSide[] = "a bind to one side does not take the other, nor another key";
constexpr char kModifiers[] = "a chord fires with its own modifiers alone";
constexpr char kText[] = "a chord reads back from its own text";

struct Modifier {
  VirtualKey either, left, right;
  KeyModifiers flag;
  const char* name;
};
constexpr Modifier kModifierKeys[] = {
    {VirtualKey::kShift, VirtualKey::kLShift, VirtualKey::kRShift, KeyModifiers::kShift, "Shift"},
    {VirtualKey::kControl, VirtualKey::kLControl, VirtualKey::kRControl, KeyModifiers::kCtrl, "Ctrl"},
    {VirtualKey::kMenu, VirtualKey::kLMenu, VirtualKey::kRMenu, KeyModifiers::kAlt, "Alt"},
};

// As the runtime decides whether a bind answers an event.
bool Fires(const rex::KeyChord& chord, VirtualKey pressed, KeyModifiers held) {
  return rex::MatchesKey(chord.key, pressed) && rex::ChordModifiersMatch(chord, held);
}

void TestSides() {
  for (const Modifier& modifier : kModifierKeys) {
    for (const VirtualKey pressed : {modifier.either, modifier.left, modifier.right}) {
      Check(Fires({modifier.either}, pressed, modifier.flag), kBothSides);
      Check(rex::GetKeyModifier(pressed) == modifier.flag, kBothSides);
    }
    Check(Fires({modifier.left}, modifier.left, modifier.flag) && !rex::MatchesKey(modifier.left, modifier.right), kOneSide);
    Check(!rex::MatchesKey(modifier.right, modifier.left), kOneSide);
    for (const Modifier& other : kModifierKeys) {
      if (other.either != modifier.either) Check(!rex::MatchesKey(modifier.either, other.left), kOneSide);
    }
    Check(!rex::MatchesKey(modifier.either, VirtualKey::kF2), kOneSide);
  }
}

void TestChords() {
  constexpr KeyModifiers kNone = KeyModifiers::kNone;
  Check(Fires({VirtualKey::kF3}, VirtualKey::kF3, kNone), kModifiers);
  for (const Modifier& modifier : kModifierKeys) {
    Check(!Fires({VirtualKey::kF3}, VirtualKey::kF3, modifier.flag), kModifiers);
    const rex::KeyChord chord{VirtualKey::kF3, modifier.flag};
    Check(Fires(chord, VirtualKey::kF3, modifier.flag) && !Fires(chord, VirtualKey::kF3, kNone), kModifiers);
    for (const Modifier& other : kModifierKeys) {
      if (other.flag != modifier.flag) Check(!Fires(chord, VirtualKey::kF3, modifier.flag | other.flag), kModifiers);
    }
    const std::string text = std::string(modifier.name) + "+F3";
    const auto parsed = rex::ParseKeyChord(text);
    Check(parsed && *parsed == chord && rex::KeyChordToString(chord) == text, kText);
  }
}

}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  ssf2t::test::Watchdog watchdog(std::chrono::seconds(100));
  TestSides();
  TestChords();
  return ssf2t::test::Finish("key chords", {}, {
      {"modifiers_ignored", {kModifiers}},
      {"right_side_ignored", {kBothSides}},
  });
}

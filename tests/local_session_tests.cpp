// The test instances of tools/online-instances (src/local_session.h): their variables, titles, controllers and windows,
// and that normal play is left alone. No window, device or connection.
//
// Run: ssf2t_local_session_tests
//      ssf2t_local_session_defect_tests --defect=<name>

#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "defect_proof.h"
#include "local_session.h"
#include "native_checks.h"
#include "local_session_pads.h"

using namespace ssf2t::test;
using namespace ssf2t::local_session;
using ssf2t::Rect;

namespace {

constexpr char kNormal[] = "normal play is not changed";
constexpr char kRead[] = "a complete instance is read";
constexpr char kRefused[] = "an instance with a wrong part is refused";
constexpr char kProfile[] = "a player takes its own profile only, never the user's";
constexpr char kNavigation[] = "each launcher is navigated with its own controller";
constexpr char kWindows[] = "the two windows are side by side inside the display's work area";
constexpr char kText[] = "the launcher's text fits half a display";
constexpr char kSound[] = "the silent game is only muted, and focus changes no game's sound";
constexpr char kOwner[] = "a player keeps its own controller and takes neither the other's nor one of two alike";

using Variables = std::map<std::string, std::string>;

#if defined(_WIN32)
constexpr char kLogs[] = "C:/local/player1/logs";
#else
constexpr char kLogs[] = "/local/player1/logs";
#endif

const Variables kComplete = {
    {kPlayerEnv, "1"}, {kInputEnv, "pad1"}, {kLogsEnv, kLogs}, {kMuteEnv, "1"},
};

Parsed Read(Variables variables, const std::vector<std::pair<std::string, std::string>>& changes = {}) {
  for (const auto& [name, value] : changes) variables[name] = value;
  return Parse([&](const char* name) {
    const auto found = variables.find(name);
    return found == variables.end() ? std::string() : found->second;
  });
}

void NormalPlay() {
  const Parsed none = Read({});
  Expect(!none.session && none.problem.empty(), kNormal, "no variables");
  Expect(!Read({{kInputEnv, "pad1"}, {kMuteEnv, "1"}}).session, kNormal, "no player");
  Expect(Title("Game", nullptr) == "Game", kNormal, "the title");
  bool every = true;
  for (size_t pad = 0; pad < 4; ++pad) every = every && NavigatesWithPad(nullptr, pad);
  Expect(!Current() && every && !NavigatesInBackground(nullptr), kNormal, "the launcher's controllers");
}

void Variables_() {
  const Parsed read = Read(kComplete);
  Expect(read.session && read.problem.empty(), kRead, "accepted");
  if (read.session) {
    const Session& one = *read.session;
    Expect(one.player == 1 && one.slot() == 0 && !one.keyboard && one.pad == 0 && one.muted, kRead, "player, input, sound");
    Expect(one.logs.is_absolute(), kRead, "logs");
    Expect(Title("Game", &one) == "SSF2T HD Remix - Player 1", kRead, "the title of player 1");
  }
  const Parsed second = Read(kComplete, {{kPlayerEnv, "2"}, {kInputEnv, "keyboard"}, {kMuteEnv, ""}});
  Expect(second.session && second.session->slot() == 1 && second.session->keyboard && !second.session->muted &&
             Title("Game", &*second.session) == "SSF2T HD Remix - Player 2",
         kRead, "player 2 with the keyboard");

  const std::pair<std::string, std::string> wrong[] = {
      {kPlayerEnv, "3"},   {kPlayerEnv, "one"}, {kInputEnv, ""},  {kInputEnv, "pad5"},
      {kInputEnv, "pad0"}, {kLogsEnv, ""},      {kLogsEnv, "logs"},
  };
  for (const auto& change : wrong) {
    const Parsed refused = Read(kComplete, {change});
    Expect(!refused.session && refused.problem.contains(change.first), kRefused, change.first + "=" + change.second);
  }
}

Session Player(int number, bool keyboard, uint32_t pad) {
  Session session;
  session.player = number;
  session.keyboard = keyboard;
  session.pad = pad;
  return session;
}

void Profile() {
  const Parsed read = Read(kComplete);
  if (!read.session) return Expect(false, kRead, "for its profile");
  const std::filesystem::path logs = kLogs, player = logs.parent_path(), root = player.parent_path();
  Expect(IsOwnProfile(*read.session, player / "user_data"), kProfile, "its own");
  Expect(IsOwnProfile(*read.session, root / "other" / ".." / "player1" / "user_data"), kProfile, "its own, written another way");
  for (const std::filesystem::path& wrong : {root / "player2" / "user_data", player, logs, root / "user_data",
                                             root.parent_path() / "ssf2t_hd_remix", player / ".." / "user_data",
                                             std::filesystem::path("user_data"), std::filesystem::path()}) {
    Expect(!IsOwnProfile(*read.session, wrong), kProfile, "refused: " + wrong.string());
  }
}

void Navigation() {
  const Session second = Player(2, false, 1);
  const Session typist = Player(2, true, 0);
  g_claimed_xinput_slot = 1;
  Expect(NavigatesWithPad(&second, 1) && !NavigatesWithPad(&second, 0) && NavigatesInBackground(&second), kNavigation, "a controller");
  Expect(!NavigatesWithPad(&typist, 1) && !NavigatesInBackground(&typist), kNavigation, "the keyboard");
  g_claimed_xinput_slot = -1;
  Expect(!NavigatesWithPad(&second, 0) && !NavigatesWithPad(&second, 1), kNavigation, "no XInput controller claimed");
}

// Two programs and the claims they hold against each other.
void Owners() {
  std::map<std::string, int> claims;
  const auto claimer = [&claims](int player) {
    return [&claims, player](const std::string& key) {
      if (claims.contains(key) && claims[key] != player) return false;
      std::erase_if(claims, [player](const auto& claim) { return claim.second == player; });
      claims[key] = player;
      return true;
    };
  };
  PadOwner first(0, claimer(1)), second(1, claimer(2));
  first.Choose({"b", "a"});
  second.Choose({"a", "b"});
  Expect(first.held() == "a" && second.held() == "b", kOwner, "found in two orders");
  Expect(!first.Takes("b", {"a", "b"}) && !second.Takes("a", {"a", "b"}), kOwner, "the other's controller");
  Expect(!first.Takes("c", {"a", "b", "c"}) && first.held() == "a", kOwner, "a third one");
  Expect(first.Takes("c", {"b", "c"}) && first.held() == "c", kOwner, "its own was replaced");

  claims.clear();
  PadOwner alike(0, claimer(1));
  alike.Choose({"same", "same"});
  Expect(alike.held().empty() && alike.ambiguous() && !alike.Takes("same", {"same", "same"}), kOwner, "two that cannot be told apart");

  claims.clear();
  PadOwner holder(0, claimer(1)), late(0, claimer(2));
  holder.Choose({"a"});
  late.Choose({"a"});
  Expect(late.held().empty() && !late.Takes("a", {"a"}), kOwner, "one controller for two players");

  PadOwner typist(-1, claimer(2));
  typist.Choose({"a", "b"});
  Expect(typist.held().empty() && !typist.Takes("b", {"a", "b"}), kOwner, "the keyboard player");
}

struct Display {
  const char* name;
  Rect work;
  float scale;
};
const Display kDisplays[] = {
    {"1920x1080, 100 %", {0, 0, 1920, 1032}, 1.0f},
    {"2560x1440, 150 %", {0, 0, 2560, 1368}, 1.5f},
    {"2560x1440, 225 %", {0, 0, 2560, 1332}, 2.25f},
    {"3840x2160, 200 %", {0, 0, 3840, 2064}, 2.0f},
    {"3440x1440, taskbar on the left", {72, 0, 3440, 1440}, 1.0f},
    {"left of and above the main display", {-2560, -1440, 0, -48}, 1.5f},
    {"1366x768", {0, 0, 1366, 728}, 1.0f},
};

void Windows() {
  const Borders borders{8, 31, 8, 8};
  for (const Display& display : kDisplays) {
    const auto framed = [&](const Rect& client) {
      return Rect{client.left - borders.left, client.top - borders.top, client.right + borders.right, client.bottom + borders.bottom};
    };
    const auto inside = [&](const Rect& r) {
      return r.left >= display.work.left && r.top >= display.work.top && r.right <= display.work.right && r.bottom <= display.work.bottom;
    };
    for (const bool game : {false, true}) {
      const int width = game ? 1280 * 16 : 1600, height = game ? 720 * 16 : 1000;
      const Rect left = ClientArea(display.work, 0, borders, width, height, game);
      const Rect right = ClientArea(display.work, 1, borders, width, height, game);
      const std::string where = std::string(display.name) + (game ? ", games" : ", launchers");
      Expect(inside(framed(left)) && inside(framed(right)), kWindows, where + ", inside");
      Expect(framed(left).right <= framed(right).left && left.width() == right.width() && left.top == right.top, kWindows, where + ", side by side");
      Expect(left.width() > display.work.width() / 3 && left.height() > 200, kWindows, where + ", large enough");
      if (game) Expect(std::abs(left.width() * 9 - left.height() * 16) <= 16, kWindows, where + ", the picture's shape");
    }
    const float text = LauncherScale(display.scale, ClientArea(display.work, 0, borders, 1 << 14, 1 << 14, false).width());
    Expect(text >= 1.0f && text <= display.scale, kText, display.name);
  }
  Expect(LauncherScale(1.5f, 1264) == 1.0f && LauncherScale(2.0f, 1904) == 1.75f && LauncherScale(1.0f, 4000) == 1.0f, kText, "the steps");
}

void Sound() {
  using Settings = std::vector<std::pair<std::string, std::string>>;
  const auto of = [](bool muted) {
    Session session = Player(1, false, 0);
    session.muted = muted;
    Settings settings;
    for (const auto& [name, value] : AudioSettings(session)) settings.emplace_back(name, value);
    return settings;
  };
  Expect(of(false) == Settings{{"apu.mute_unfocused", "false"}}, kSound, "the heard game");
  Expect(of(true) == Settings{{"apu.mute_unfocused", "false"}, {"apu.mute", "true"}}, kSound, "the silent game");
}

void Everything() {
  NormalPlay();
  Variables_();
  Profile();
  Navigation();
  Windows();
  Owners();
  Sound();
}

const DefectProof kDefects[] = {
    {"claim_ignored", {kOwner}}, {"window_off_display", {kWindows}}, {"moved_to_other", {kOwner}},
    {"alike_taken", {kOwner}},   {"focus_mutes", {kSound}},          {"normal_play_is_local", {kNormal}},
    {"wrong_profile_accepted", {kProfile}},
};

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  FailIfStuck(std::chrono::seconds(60));
  const std::string_view asked = argc > 1 ? argv[1] : "";
  if (asked.empty()) {
    Everything();
    std::printf("the test instances: %d checks, %d failures\n", g_checks, g_failures);
    return g_checks > 0 && g_failures == 0 ? 0 : 1;
  }
#if defined(SSF2T_HAS_DEFECTS)
  for (const DefectProof& known : kDefects) {
    if (asked != "--defect=" + std::string(known.name)) continue;
    return ProveDefect(known, [] {
      g_defective = !ssf2t::test::g_defect.empty();
      Everything();
    }, g_failed);
  }
#endif
  return SetupFailed("no such defect in this build");
}

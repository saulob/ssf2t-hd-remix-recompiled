// Each player's controller in a test instance, on the SDK's own SDL3 driver and input system, with SDL virtual controllers.
//
// Run: ssf2t_local_controller_tests
//      ssf2t_local_controller_defect_tests --defect=<name>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL.h>
#include <rex/hid/input_system.h>

#include "defect_proof.h"
#include "local_session_pads.h"
#include "native_checks.h"
#include "online/instance.h"
#include "virtual_pad.h"

using namespace ssf2t::test;
using namespace ssf2t::local_session;

namespace {

constexpr char kOwn[] = "a player's game reads its own controller as its first and no other";
constexpr char kPlayed[] = "every button, stick and trigger of the player's controller reaches the game, and nothing of the other's";
constexpr char kRumble[] = "vibration reaches this player's controller only";
constexpr char kTaken[] = "a controller the other player holds is not taken";
constexpr char kAlike[] = "two controllers that cannot be told apart are given to neither";
constexpr char kGhost[] = "an unplugged controller leaves nothing behind";
constexpr char kBack[] = "a controller that comes back or is replaced works again";
constexpr char kKeys[] = "the keyboard player opens no controller";
constexpr char kNoKeys[] = "the keyboard plays in the keyboard player's game only";
constexpr char kFocus[] = "the keyboard plays while its window has the focus only";
constexpr char kBackground[] = "a controller plays without the focus";
constexpr char kReleased[] = "a game that closed leaves its controller to the one that replaces it";

constexpr int kHalf = 16384;

// One player's program: it claims its controller and then starts the runtime, in that order.
class Game {
 public:
  Game(const std::filesystem::path& root, int player, bool keyboard = false) {
    session_.player = player;
    session_.keyboard = keyboard;
    session_.pad = uint32_t(player - 1);
    session_.logs = root / ("player" + std::to_string(player)) / "logs";
    StartPads(session_);
    started_ = app_.Start();
  }
  ~Game() {
    if (started_) app_.Shutdown();
    StopPads();
  }

  bool started() const { return started_; }

  rex::hid::PadState Read(uint32_t user = 0) {
    SDL_UpdateJoysticks();
    const auto reading = app_.input().GetState(user);
    return reading ? reading->state : rex::hid::PadState{};
  }
  // The product number of a user's controller, 0 for none.
  uint16_t At(uint32_t user) {
    Read();
    const auto info = app_.input().GetPadInfo(user);
    return info ? info->product : 0;
  }
  // Every open controller vibrates with the game's first user, so one that also is open is seen.
  bool Only(uint16_t product) {
    const auto rumbles = [] {
      std::vector<int> counts;
      for (const VirtualPad* pad : VirtualPad::all) counts.push_back(pad->rumbles());
      return counts;
    };
    const bool first = At(0) == product && !At(1) && !At(2) && !At(3);
    const std::vector<int> before = rumbles();
    Vibrate(true);
    const std::vector<int> after = rumbles();
    Vibrate(false);
    bool only = first;
    for (size_t i = 0; i < after.size(); ++i) {
      only = only && (after[i] > before[i]) == (VirtualPad::all[i]->ok() && VirtualPad::all[i]->product() == product);
    }
    return only;
  }
  void Focus(bool focused) { app_.Focus(focused); }
  void Key(bool down) { app_.Key(rex::VirtualKey::kSpace, down); }  // ReXGlue binds it to A
  void Vibrate(bool on) {
    const uint16_t speed = on ? 0xFFFF : 0;
    (void)app_.input().SetVibration(0, {speed, speed});
    SDL_UpdateJoysticks();
  }

 private:
  Session session_;
  SessionApp app_{"ssf2t_local_controller_tests", &session_};
  bool started_ = false;
};

bool Neutral(const rex::hid::PadState& state) {
  return !state.buttons && !state.left_trigger && !state.right_trigger && !state.thumb_lx && !state.thumb_ly &&
         !state.thumb_rx && !state.thumb_ry;
}

struct Press {
  SDL_GamepadButton button;
  uint16_t bit;
};
constexpr Press kPresses[] = {
    {SDL_GAMEPAD_BUTTON_SOUTH, rex::hid::kPadA},
    {SDL_GAMEPAD_BUTTON_EAST, rex::hid::kPadB},
    {SDL_GAMEPAD_BUTTON_WEST, rex::hid::kPadX},
    {SDL_GAMEPAD_BUTTON_NORTH, rex::hid::kPadY},
    {SDL_GAMEPAD_BUTTON_START, rex::hid::kPadStart},
    {SDL_GAMEPAD_BUTTON_BACK, rex::hid::kPadBack},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, rex::hid::kPadLeftShoulder},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, rex::hid::kPadRightShoulder},
    {SDL_GAMEPAD_BUTTON_DPAD_UP, rex::hid::kPadDPadUp},
    {SDL_GAMEPAD_BUTTON_DPAD_DOWN, rex::hid::kPadDPadDown},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, rex::hid::kPadDPadLeft},
    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, rex::hid::kPadDPadRight},
};

void Play(Game& game, VirtualPad& own, VirtualPad& other, const std::string& who) {
  for (const Press& press : kPresses) {
    own.Button(press.button, true);
    const bool held = game.Read().buttons == press.bit && game.Read().buttons == press.bit;
    own.Button(press.button, false);
    const bool released = Neutral(game.Read());
    other.Button(press.button, true);
    const bool unheard = Neutral(game.Read());
    other.Button(press.button, false);
    Expect(held && released && unheard, kPlayed, who + ", button " + std::to_string(int(press.button)));
  }

  // Opposite directions at the same moment, and two moves of one player at once.
  own.Button(SDL_GAMEPAD_BUTTON_DPAD_LEFT, true);
  own.Button(SDL_GAMEPAD_BUTTON_SOUTH, true);
  other.Button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT, true);
  other.Button(SDL_GAMEPAD_BUTTON_NORTH, true);
  Expect(game.Read().buttons == (rex::hid::kPadDPadLeft | rex::hid::kPadA), kPlayed, who + ", both players at once");
  own.Button(SDL_GAMEPAD_BUTTON_DPAD_LEFT, false);
  own.Button(SDL_GAMEPAD_BUTTON_SOUTH, false);
  other.Button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT, false);
  other.Button(SDL_GAMEPAD_BUTTON_NORTH, false);

  game.Key(true);
  Expect(Neutral(game.Read()), kNoKeys, who);
  game.Key(false);
  game.Focus(false);
  own.Button(SDL_GAMEPAD_BUTTON_SOUTH, true);
  Expect(game.Read().buttons == rex::hid::kPadA, kBackground, who);
  own.Button(SDL_GAMEPAD_BUTTON_SOUTH, false);
  game.Focus(true);

  other.Axis(SDL_GAMEPAD_AXIS_LEFTX, 32767);
  own.Axis(SDL_GAMEPAD_AXIS_LEFTX, -32768);
  own.Axis(SDL_GAMEPAD_AXIS_LEFTY, -32768);
  own.Axis(SDL_GAMEPAD_AXIS_RIGHTX, 32767);
  own.Axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 32767);
  own.Axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
  const rex::hid::PadState analog = game.Read();
  Expect(analog.thumb_lx < -kHalf && analog.thumb_ly > kHalf && analog.thumb_rx > kHalf && analog.left_trigger == 255 &&
             analog.right_trigger == 255,
         kPlayed, who + ", sticks and triggers");

  const int own_before = own.rumbles(), other_before = other.rumbles();
  game.Vibrate(true);
  Expect(own.rumbles() > own_before && other.rumbles() == other_before, kRumble, who);
}

void Players(const std::filesystem::path& root) {
  for (const int player : {1, 2}) {
    for (const bool reversed : {false, true}) {
      VirtualPad later(reversed ? 1 : 2), first(reversed ? 2 : 1);
      VirtualPad& one = reversed ? later : first;
      VirtualPad& two = reversed ? first : later;
      VirtualPad& own = player == 1 ? one : two;
      VirtualPad& other = player == 1 ? two : one;
      const std::string who = "player " + std::to_string(player) + (reversed ? ", found the other way round" : "");
      Game game(root, player);
      Expect(game.started() && own.ok() && other.ok(), kOwn, who + ", started");
      const bool mine = game.Only(own.product());
      Expect(mine, kOwn, who);
      if (mine) Play(game, own, other, who);
    }
  }
}

void TheOtherHolds(const std::filesystem::path& root) {
  VirtualPad one(1), two(2);
  const auto held = ssf2t::online::InstanceLock::TryAcquire(root / "pads" / Claim(1));
  Game game(root, 1);
  Expect(held && game.Only(2), kTaken, "its first choice is the other's");
}

void Alike(const std::filesystem::path& root) {
  VirtualPad one(1), two(1);
  Game game(root, 1);
  one.Button(SDL_GAMEPAD_BUTTON_SOUTH, true);
  two.Button(SDL_GAMEPAD_BUTTON_EAST, true);
  Expect(!game.At(0) && !game.At(1) && Neutral(game.Read()), kAlike, "two of one model and no path");
}

void Unplugged(const std::filesystem::path& root) {
  VirtualPad own(1), other(2);
  const auto held = ssf2t::online::InstanceLock::TryAcquire(root / "pads" / Claim(2));
  Game game(root, 1);
  const bool mine = game.Only(1);
  Expect(held && mine, kOwn, "before unplugging");
  if (!mine) return;

  own.Button(SDL_GAMEPAD_BUTTON_SOUTH, true);
  own.Detach();
  const bool gone = !game.At(0) && Neutral(game.Read());
  Expect(gone, kGhost, "unplugged with a button held");
  if (!gone) return;
  other.Detach();
  other.Attach();
  const bool left = !game.At(0);
  Expect(left, kTaken, "the other's is plugged in again");
  if (!left) return;

  own.Attach();
  const bool back = game.Only(1);
  own.Button(SDL_GAMEPAD_BUTTON_EAST, true);
  Expect(back && game.Read().buttons == rex::hid::kPadB, kBack, "the same one comes back");
  own.Detach();
  VirtualPad spare(3);
  Expect(game.Only(3), kBack, "another one is plugged in");
}

void Keyboard(const std::filesystem::path& root) {
  VirtualPad one(1), two(2);
  Game game(root, 2, true);
  one.Button(SDL_GAMEPAD_BUTTON_EAST, true);
  Expect(!game.At(0) && !game.At(1) && Neutral(game.Read()), kKeys, "with two controllers connected");
  one.Button(SDL_GAMEPAD_BUTTON_EAST, false);
  game.Key(true);
  Expect(game.Read().buttons == rex::hid::kPadA, kFocus, "with the focus");
  game.Focus(false);
  Expect(Neutral(game.Read()), kFocus, "the focus left with the key held");
  game.Key(true);
  Expect(Neutral(game.Read()), kFocus, "a key without the focus");
  game.Key(false);
  game.Focus(true);
  Expect(Neutral(game.Read()), kFocus, "the focus is back");
}

void Released(const std::filesystem::path& root) {
  VirtualPad one(1);
  {
    Game game(root, 1);
    Expect(game.Only(1), kOwn, "before closing");
  }
  Expect(bool(ssf2t::online::InstanceLock::TryAcquire(root / "pads" / Claim(1))), kReleased, "after closing");
}

// Its own folder: the gate runs the counterproofs at the same time as the healthy run.
template <typename Walk>
void InOwnFolder(const Walk& walk) {
  const auto started = std::chrono::steady_clock::now().time_since_epoch().count();
  const std::filesystem::path root = std::filesystem::temp_directory_path() / ("ssf2t_local_controller_" + std::to_string(started));
  std::error_code ec;
  walk(root);
  std::filesystem::remove_all(root, ec);
}

void Everything() {
  InOwnFolder([](const std::filesystem::path& root) {
    Players(root);
    TheOtherHolds(root);
    Alike(root);
    Unplugged(root);
    Keyboard(root);
    Released(root);
  });
}

const DefectProof kDefects[] = {
    {"filter_lets_all", {kOwn, kTaken, kAlike, kKeys}},
    {"held_claim_ignored", {kTaken}},
    {"removal_hidden", {kGhost}},
    {"claim_kept", {kReleased}},
    {"shared_controller", {kOwn, kTaken}},
    {"lost_in_background", {kBackground}},
    {"keyboard_plays_too", {kNoKeys}},
};

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  FailIfStuck(std::chrono::seconds(180));
  if (!OnlyVirtualControllers()) return SetupFailed("SDL's joysticks");
  const std::string_view asked = argc > 1 ? argv[1] : "";
  if (asked.empty()) {
    Everything();
    std::printf("each player's controller: %d checks, %d failures\n", g_checks, g_failures);
    return g_checks > 0 && g_failures == 0 ? 0 : 1;
  }
#if defined(SSF2T_HAS_DEFECTS)
  for (const DefectProof& known : kDefects) {
    if (asked != "--defect=" + std::string(known.name)) continue;
    // A kept claim would also block the other scenarios, so only its own one runs.
    const bool alone = known.name == std::string_view("claim_kept");
    return ProveDefect(known, [alone] { alone ? InOwnFolder(Released) : Everything(); }, g_failed);
  }
#endif
  return SetupFailed("no such defect in this build");
}

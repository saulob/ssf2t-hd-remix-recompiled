// Issues #19 and #26 and bug reports SSF2-28576Y, SSF2-3HBC4R and SSF2-9VLGXF on a recompiled image: the game's own menu flows and functions, with the
// port's hooks, against a local service (SSF2T_LOBBY_TEST_URL) over loopback. Exits 77 without the service or the game
// files.
// Run: ssf2t_online_access_tests base013|tu023 [--report=SSF2-28576Y|--report=SSF2-9VLGXF]
//      [--defect=license-from-settings-file|license-lost|trial-always-full]

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <regex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

#include <rex/kernel/object/kernel_thread.h>
#include <rex/kernel/object/notification_broadcaster.h>
#include <rex/kernel/thread_registry.h>
#include <rex/kernel/title_paths.h>
#include <rex/platform/file.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/image.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/settings_registry.h>

#include "connection_test_gate.h"
#include "game_files.h"
#include "game_license.h"
#include "guest_image.h"
#include "guest_memory.h"
#include "localization/ui_text.h"
#include "match_input.h"
#include "menu_flow.h"
#include "netplay/lobby_mux.h"
#include "netplay/session.h"
#include "netplay/udp_transport.h"
#include "online/identity.h"
#include "online/online_service.h"
#include "online_runtime.h"
#include "platform.h"
#include "player_match.h"
#include "player_match_guest.h"
#include "player_match_invite.h"
#include "player_match_lobby.h"
#include "port_settings.h"
#include "purchase_menus.h"
#include "setting_access.h"
#include "title_runtime_support.h"

REX_EXTERN(base013_sub_823C96C8);
REX_EXTERN(base013_sub_823C9668);
REX_EXTERN(base013_sub_823C6DF8);
REX_EXTERN(base013_sub_823C6AD8);
REX_EXTERN(base013_sub_839C5180);
REX_EXTERN(base013_sub_839C23E0);
REX_EXTERN(base013_sub_839C2B00);
REX_EXTERN(base013_sub_839C2790);
REX_EXTERN(base013_sub_839C2590);
REX_EXTERN(base013_sub_839C2E38);
REX_EXTERN(base013_sub_824206A8);
REX_EXTERN(base013_sub_82420638);
REX_EXTERN(base013_sub_823C6790);
REX_EXTERN(tu023_sub_823C9CC0);
REX_EXTERN(tu023_sub_823C9C60);
REX_EXTERN(tu023_sub_823C73F0);
REX_EXTERN(tu023_sub_823C7100);
REX_EXTERN(tu023_sub_839C58E0);
REX_EXTERN(tu023_sub_839C2B40);
REX_EXTERN(tu023_sub_839C3260);
REX_EXTERN(tu023_sub_839C2EF0);
REX_EXTERN(tu023_sub_839C2CF0);
REX_EXTERN(tu023_sub_839C3598);
REX_EXTERN(tu023_sub_82420E68);
REX_EXTERN(tu023_sub_82420DF8);
REX_EXTERN(tu023_sub_823C6DB8);

namespace fs = std::filesystem;
namespace online = ssf2t::online;
namespace netplay = ssf2t::netplay;

namespace {

std::atomic<uint32_t> g_pad_buttons[4];
std::atomic<uint32_t> g_pads_connected{0x1};
std::atomic<uint32_t> g_net_start_result{0};
std::atomic<int> g_net_starts{0};
std::atomic<int> g_marketplace{0};

}  // namespace

// Sign-in starts a per-user worker and the netcode, which need the running game's state; neither decides the result.
REX_HOOK_RAW(base013_sub_823D8DE0) {}
REX_HOOK_RAW(tu023_sub_823D94A8) {}
REX_HOOK_RAW(base013_sub_82422B68) {
  ++g_net_starts;
  ctx.r3.u64 = g_net_start_result.load();
}
REX_HOOK_RAW(base013_sub_82422E78) { ctx.r3.u64 = 0; }
REX_HOOK_RAW(tu023_sub_82423358) {
  ++g_net_starts;
  ctx.r3.u64 = g_net_start_result.load();
}
REX_HOOK_RAW(tu023_sub_82423668) { ctx.r3.u64 = 0; }

REX_EXTERN(__imp__XNotifyGetNext);
REX_EXTERN(__imp__XamShowMarketplaceUI) {
  (void)base;
  ++g_marketplace;
  ctx.r3.u64 = 0;
}

// The controllers: user 0 is also the keyboard.
REX_EXTERN(__imp__XamInputGetState) {
  const uint32_t user = ctx.r3.u32;
  const uint32_t state = ctx.r5.u32;
  if (user > 3 || !(g_pads_connected.load() & (1u << user))) {
    ctx.r3.u64 = 1167;
    return;
  }
  static std::atomic<uint32_t> packet{0};
  if (state) {
    std::memset(base + state, 0, 16);
    ssf2t::StoreBE32(base, state, ++packet);
    ssf2t::StoreBE16(base, state + 4, uint16_t(g_pad_buttons[user].load()));
  }
  ctx.r3.u64 = 0;
}

namespace {

std::atomic<online::OnlineService*> g_service{nullptr};

}  // namespace

namespace ssf2t {

online::OnlineService& Online() { return *g_service.load(); }

// The lobby's packet log is not part of this test.
void ResetLobbyTelemetry() {}

}  // namespace ssf2t

namespace {

// kLicenseFromSettingsFile is 0.4.0, purchase screens included; kLicenseLost is its lost license with the menus of today.
enum class Defect { kNone, kLicenseFromSettingsFile, kLicenseLost, kTrialAlwaysFull };
Defect g_defect = Defect::kNone;
bool g_report = false;
bool g_two_friends = false;  // SSF2-9VLGXF

int g_checks = 0;
int g_failures = 0;
std::set<std::string> g_failed;

void Expect(bool ok, const char* what, int line) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  g_failed.insert(what);
  std::printf("  %s line %d: %s\n", g_defect == Defect::kNone ? "FAIL" : "caught", line, what);
  std::fflush(stdout);
}

#define EXPECT(condition, what) Expect(static_cast<bool>(condition), what, __LINE__)
#define CHECK(condition) EXPECT(condition, #condition)

constexpr char kLicensedRuns[] = "a licensed install runs as the full game";
constexpr char kOnlineMatchReached[] = "Online Match reaches the Player Match";
constexpr char kNotReadyRefused[] = "an install that is not ready does not start";
constexpr char kNoPurchase[] = "no menu offers the purchase screen";
constexpr char kNoMarketplace[] = "nothing opens the marketplace";
constexpr char kBackLeaves[] = "A and B leave the purchase screen";
constexpr char kPurchaseTrap[] = "the purchase screen cannot trap the player";
constexpr char kRefusalOnce[] = "a refused Online Match shows one popup and returns to the menu";
constexpr char kInviteTrap[] = "a refused invite shows one popup and is dropped";

constexpr char kMainMenu[] = "gameflow_fsm_Main_Menu_control_i000";
constexpr char kMultiplayerMenu[] = "multiplayer_game_fsm_MultiplayerGame_control_i000";
constexpr char kPurchaseScreen[] = "upsell_fsm_Upsell_i000";
constexpr char kPlayerMatchPush[] = "GameFlowPush(player_match_fsm)";

struct Build {
  const char* mode;
  ssf2t::GuestVersion guest;
  const char* service_guest;
  PPCFunc* is_full_version;
  uint32_t license_cache;
  PPCFunc* request_online_sign_in;
  PPCFunc* set_in_online_zone;
  PPCFunc* input_get_state;
  PPCFunc* session_create;
  PPCFunc* session_search;
  PPCFunc* session_leave_local;
  PPCFunc* session_delete;
  PPCFunc* invite_info;
  PPCFunc* decline_invite;
  PPCFunc* buy_full_version;
  uint32_t user_index;
  uint32_t ui_input_pointer;
  uint32_t error_title;
  uint32_t error_message;
  uint32_t error_level;
  uint32_t net_manager;
  PPCFunc* has_invite;
  PPCFunc* get_error_level;
};

template <typename G>
Build MakeBuild(ssf2t::GuestVersion guest, const char* service_guest, PPCFunc* is_full_version,
                uint32_t license_cache, PPCFunc* sign_in, PPCFunc* zone, PPCFunc* input, PPCFunc* create,
                PPCFunc* search, PPCFunc* leave, PPCFunc* destroy, PPCFunc* invite, PPCFunc* decline, PPCFunc* buy,
                PPCFunc* has_invite, PPCFunc* error_level) {
  return {G::kName,   guest,  service_guest, is_full_version, license_cache,   sign_in,       zone,
          input,      create, search,        leave,           destroy,         invite,        decline,
          buy,        G::kUserIndex, G::kUiInputPointer, G::kErrorTitle, G::kErrorMessage, G::kErrorLevel,
          G::kNetManager, has_invite, error_level};
}

Build SelectBuild(const std::string& mode) {
  if (mode == "tu023") {
    return MakeBuild<ssf2t::TitleUpdate023PlayerMatch>(
        ssf2t::GuestVersion::kTitleUpdate023, online::kGuestTu023, tu023_sub_823C9C60, 0x83E38478, tu023_sub_823C73F0,
        tu023_sub_823C7100, tu023_sub_839C58E0, tu023_sub_839C2B40, tu023_sub_839C3260, tu023_sub_839C2EF0,
        tu023_sub_839C2CF0, tu023_sub_839C3598, tu023_sub_82420E68, tu023_sub_823C9CC0, tu023_sub_82420DF8,
        tu023_sub_823C6DB8);
  }
  return MakeBuild<ssf2t::Base013PlayerMatch>(
      ssf2t::GuestVersion::kBase013, online::kGuestBase013, base013_sub_823C9668, 0x83E37F60, base013_sub_823C6DF8,
      base013_sub_823C6AD8, base013_sub_839C5180, base013_sub_839C23E0, base013_sub_839C2B00, base013_sub_839C2790,
      base013_sub_839C2590, base013_sub_839C2E38, base013_sub_824206A8, base013_sub_823C96C8, base013_sub_82420638,
      base013_sub_823C6790);
}

double Now() {
  static const auto start = std::chrono::steady_clock::now();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

bool WaitFor(const std::function<bool()>& done, double seconds = 10.0) {
  const double deadline = Now() + seconds;
  while (Now() < deadline) {
    if (done()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

// Advanced past every retry delay, so a restored service is reconnected to at once.
std::atomic<double> g_clock_offset{0};

std::atomic<int> g_refused{0};

// The real link to the local service. The test can cut it, or move the peer's port to where nothing answers, which
// leaves no direct path.
class CuttableChannel final : public online::LobbyChannel {
 public:
  CuttableChannel(const std::string& url, const std::atomic<bool>& down, const std::atomic<bool>& held,
                  const std::atomic<uint16_t>& dead_port)
      : down_(down), held_(held), dead_port_(dead_port) {
    if (!down_) inner_ = online::OpenLobbyLink(url);
  }
  bool Poll(online::ChannelEvent& out) override {
    if (down_ || !inner_) {
      if (reported_) return false;
      reported_ = true;
      if (inner_) inner_->Close();
      out = {online::ChannelEvent::Kind::kClosed, "cut"};
      return true;
    }
    if (held_ || !inner_->Poll(out)) return false;
    if (const uint16_t dead = dead_port_; dead && out.text.find("\"ev\":\"match.peer\"") != std::string::npos) {
      out.text = std::regex_replace(out.text, std::regex("\"port\":\\d+"), "\"port\":" + std::to_string(dead));
    }
    return true;
  }
  void Send(const std::string& text) override {
    if (inner_ && !down_) inner_->Send(text);
  }
  bool SendBinary(std::vector<uint8_t>&& bytes) override {
    return inner_ && !down_ && inner_->SendBinary(std::move(bytes));
  }
  void Close() override {
    if (inner_) inner_->Close();
  }

 private:
  const std::atomic<bool>& down_;
  const std::atomic<bool>& held_;
  const std::atomic<uint16_t>& dead_port_;
  std::unique_ptr<online::LobbyChannel> inner_;
  bool reported_ = false;
};

online::ConnectionFacts GoodFacts() {
  online::ConnectionFacts facts;
  facts.lobby_ok = true;
  facts.udp_ok = true;
  facts.second_answer = true;
  facts.same_mapping = true;
  facts.udp_port = 7001;
  return facts;
}

struct LauncherSettings final : trg::SettingsStore {
  std::map<std::string, std::string, std::less<>> values;
  std::string Get(std::string_view key, std::string_view def) const override {
    const auto found = values.find(key);
    return found == values.end() || found->second.empty() ? std::string(def) : found->second;
  }
  void Set(std::string_view key, std::string value) override { values[std::string(key)] = std::move(value); }
  bool Save() override { return true; }
};

struct Player {
  netplay::OnlineGameSocket socket;
  std::atomic<bool> down{false};
  std::atomic<bool> held{false};  // the service's messages wait
  std::atomic<int> verdict{0};
  std::atomic<uint16_t> dead_port{0};
  std::mutex log_mutex;
  std::vector<std::string> lines;
  std::unique_ptr<online::OnlineService> service;
  std::string id;

  Player(const std::string& url, const char* guest, char fill, const std::string& name, const std::string& lan,
         std::initializer_list<uint16_t> ports) {
    socket.Open(ports, true);
    online::ServiceConfig config;
    config.url = url;
    config.guest = guest;
    config.version = "0.4.0";
    config.platform = "Windows";
    config.lan = {lan};
    config.stun = "off";
    config.upnp = false;
    config.synchronous_probes = true;
    config.game_socket = &socket;
    config.host_port = config.join_port = socket.bound_port();
    config.log = [this, name](const std::string& line) {
      std::printf("  [%s] %s\n", name.c_str(), line.c_str());
      if (line.find("failed code=") != std::string::npos) ++g_refused;
      std::lock_guard<std::mutex> lock(log_mutex);
      lines.push_back(line);
    };
    config.identity = [fill] {
      online::Identity identity;
      identity.token = std::string(64, fill);
      identity.player_id = online::DerivePlayerId(identity.token);
      return identity;
    };
    config.open_channel = [this](const std::string& target) -> std::unique_ptr<online::LobbyChannel> {
      return std::make_unique<CuttableChannel>(target, down, held, dead_port);
    };
    config.test = [this](const online::ConnectionTestRequest&) {
      online::ConnectionFacts facts = GoodFacts();
      if (verdict == 1) {
        facts.udp_port = 0;
        facts.closed_ports = "7001 or 7002";
      }
      if (verdict == 2) facts.lobby_ok = false;
      return online::SummarizeConnection(facts);
    };
    id = online::DerivePlayerId(std::string(64, fill));
    service = std::make_unique<online::OnlineService>(std::move(config));
    service->Apply({true, name});
  }
  online::Snapshot snapshot() const { return service->snapshot(); }
  size_t LogSize() {
    std::lock_guard<std::mutex> lock(log_mutex);
    return lines.size();
  }
  bool Logged(size_t since, const char* text) {
    std::lock_guard<std::mutex> lock(log_mutex);
    for (size_t i = since; i < lines.size(); ++i) {
      if (lines[i].find(text) != std::string::npos) return true;
    }
    return false;
  }
  bool SignedIn() const {
    const online::Snapshot now = snapshot();
    return now.connection == online::Connection::kOnline && !now.friend_code.empty();
  }
};

// Updates every player, as the presenting thread does in the game.
class Pump {
 public:
  Pump() : thread_([this] { Run(); }) {}
  ~Pump() {
    stop_ = true;
    thread_.join();
  }
  void Add(Player* player) {
    std::lock_guard<std::mutex> lock(mutex_);
    players_.push_back(player);
  }
  void Remove(Player* player) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::erase(players_, player);
  }

 private:
  void Run() {
    while (!stop_) {
      {
        std::lock_guard<std::mutex> lock(mutex_);
        for (Player* player : players_) player->service->Update(Now() + g_clock_offset.load());
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }
  std::mutex mutex_;
  std::vector<Player*> players_;
  std::atomic<bool> stop_{false};
  std::thread thread_;
};

bool BecomeFriends(Player& a, Player& b) {
  if (!WaitFor([&] { return a.SignedIn() && b.SignedIn(); })) return false;
  const auto friends = [&] {
    return !a.snapshot().friends.empty() && !b.snapshot().friends.empty() && a.snapshot().friends[0].online &&
           b.snapshot().friends[0].online;
  };
  if (WaitFor(friends, 1.0)) return true;
  if (a.service->AddFriend(b.snapshot().friend_code) != online::FriendRequestResult::kSent) return false;
  if (!WaitFor([&] { return !b.snapshot().incoming.empty(); })) return false;
  b.service->AcceptFriend(a.id);
  return WaitFor(friends);
}

uint64_t Millis() { return uint64_t(Now() * 1000); }

// Stands in for the recompiled fight: its state depends on both players' inputs on every frame.
class ToyFight final : public netplay::Simulation {
 public:
  bool Save(std::vector<uint8_t>& out) override {
    out.resize(sizeof state_);
    std::memcpy(out.data(), &state_, sizeof state_);
    return true;
  }
  bool Load(const std::vector<uint8_t>& in) override {
    if (in.size() != sizeof state_) return false;
    std::memcpy(&state_, in.data(), sizeof state_);
    return true;
  }
  bool Advance(const netplay::InputWord (&inputs)[netplay::kPlayers], bool) override {
    state_.hash = (state_.hash ^ (uint64_t(inputs[0]) << 32 | uint64_t(inputs[1]))) * 0x100000001b3ull;
    history[state_.frame++] = state_.hash;
    return true;
  }
  uint32_t Checksum() override { return uint32_t(state_.hash ^ state_.hash >> 32); }

  std::map<uint32_t, uint64_t> history;

 private:
  struct {
    uint64_t hash = 1;
    uint32_t frame = 0;
  } state_;
};

// One side of a fight connection, wired as the fight hook wires it.
struct FightSide {
  FightSide(netplay::OnlineGameSocket& socket, const netplay::SessionConfig& config)
      : mux(socket), session(config, mux) {}
  netplay::LobbyMux mux;
  netplay::Session session;
};

void WriteBytes(const fs::path& file, const std::string& bytes) {
  std::ofstream(file, std::ios::binary) << bytes;
}

std::string ReadBytes(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), {});
}

void LinkFile(const fs::path& from, const fs::path& to) {
  std::error_code ec;
  fs::create_hard_link(from, to, ec);
  if (ec) fs::create_symlink(from, to, ec);
  if (ec) fs::copy_file(from, to);
}

// The menus as the player walks them: error popups, history, choices and the screens the flows push.
struct Menus {
  explicit Menus(std::map<std::string, std::string> flows) : documents(std::move(flows)), flow(documents) {
    flow.engine_rules = true;
  }

  std::map<std::string, std::string> documents;
  ssf2t::test::MenuFlow flow;
  std::vector<std::string> screens;
  std::string pressed;
  bool leaving = false;
  bool save_busy = false;

  // A screen pops once per frame.
  void Frames() {
    for (int frame = 0; frame < 8; ++frame) flow.Settle();
  }
  void Send(const char* signal) {
    flow.Send(signal);
    Frames();
  }
  void Press(const char* button) {
    pressed = button;
    Frames();
    pressed.clear();
  }
  void DismissPopup() {
    Send("screen_transition_done");
    Send("continue");
    Send("outro_screen_transition_done");
  }
  bool Popup() const { return flow.document() == "error_message_fsm"; }
  int Popups() const {
    return int(std::count(flow.visited().begin(), flow.visited().end(), "error_message_fsm_PopUp_i000"));
  }
  int Matches() const { return int(std::count(flow.calls().begin(), flow.calls().end(), kPlayerMatchPush)); }
  bool At(const char* state) const { return flow.state() == state; }
};

struct Harness {
  Build build;
  fs::path source;
  fs::path work;
  std::string url;
  std::map<std::string, std::string> shipped;    // the menu flows as the game has them
  std::map<std::string, std::string> documents;  // and as the port has the game read them
  Pump pump;
  std::unique_ptr<Player> guest;
  std::unique_ptr<Player> peer;
  rex::kernel::TitleRuntime* runtime = nullptr;
  uint32_t scratch = 0;
  uint32_t invite_listener = 0;
  PPCContext* ctx = nullptr;
  uint8_t* base = nullptr;
  bool invite_delivered = false;
  bool healthy_walk_passed = false;
  netplay::UdpTransport dead_end;

  bool Update() const { return build.guest == ssf2t::GuestVersion::kTitleUpdate023; }
  fs::path Game() const { return source / "game/extracted"; }

  void MakeInstall(const fs::path& dir) const {
    fs::create_directories(dir);
    fs::copy_file(Game() / "default.xex", dir / "default.xex", fs::copy_options::overwrite_existing);
    if (Update()) fs::copy_file(Game() / "default.xexp", dir / "default.xexp", fs::copy_options::overwrite_existing);
    LinkFile(Game() / "flog_x360.fpg", dir / "flog_x360.fpg");
  }

  uint32_t Call(PPCFunc* function, std::initializer_list<uint32_t> args = {},
                std::initializer_list<std::pair<uint32_t, uint32_t>> stack = {}) {
    PPCContext saved = *ctx;
    ctx->r1.u32 -= 0x200;
    PPCRegister* registers[] = {&ctx->r3, &ctx->r4, &ctx->r5, &ctx->r6, &ctx->r7, &ctx->r8, &ctx->r9, &ctx->r10};
    size_t index = 0;
    for (const uint32_t arg : args) registers[index++]->u64 = arg;
    for (const auto& [offset, value] : stack) ssf2t::StoreBE32(base, ctx->r1.u32 + offset, value);
    ctx->lr = 0;
    function(*ctx, base);
    const uint32_t result = ctx->r3.u32;
    *ctx = saved;
    return result;
  }

  uint32_t Alloc(uint32_t size) {
    const uint32_t address = runtime->GetGuestHeap().SystemHeapAlloc(size);
    std::memset(base + address, 0, size);
    return address;
  }

  bool GuestFullVersion() {
    base[build.license_cache] = 0;
    return Call(build.is_full_version) != 0;
  }

  // The app's own start of the title, except under the defect being demonstrated.
  template <typename Launch>
  auto StartTitle(const fs::path& install, Launch&& launch, decltype(launch()) refused) {
    if (g_defect == Defect::kLicenseFromSettingsFile || g_defect == Defect::kLicenseLost) return launch();
    if (g_defect == Defect::kTrialAlwaysFull) {
      ssf2t::ApplyGameLicense(ssf2t::GameFiles::kReady);
      return launch();
    }
    return ssf2t::StartTitle(install, std::forward<Launch>(launch),
                             [&refused](const ssf2t::GameCheck&) { return std::move(refused); });
  }

  // True when `install` starts and runs as the full version.
  bool StartsFull(const fs::path& install) {
    return StartTitle(install, [this] { return GuestFullVersion(); }, false);
  }

  // A session no player reaches: a running game that the license was taken from.
  void LoseLicense() {
    CHECK(ssf2t::ApplyGameLicense(ssf2t::GameFiles::kUnlicensed));
    CHECK(!GuestFullVersion());
  }

  const std::map<std::string, std::string>& Flows() const {
    return g_defect == Defect::kLicenseFromSettingsFile ? shipped : documents;
  }

  void ReadFlows() {
    shipped = documents = ssf2t::test::FlowDocuments(Game() / "flog_x360.fpg");
    size_t removed = 0;
    for (auto& [name, xml] : documents) removed += ssf2t::RemovePurchaseStates(xml) == ssf2t::PurchaseRemoval::kRemoved;
    EXPECT(removed == std::size(ssf2t::kPurchaseFlows), "the purchase states of every flow are removed");
  }

  void ClearLicense() {
    if (rex::SettingBase* setting = ssf2t::FindSetting(ssf2t::kLicenseSetting)) (void)setting->Reset();
  }

  void LicensesAndInstalls() {
    std::printf("installs in any folder run as the full game, others do not start\n");
    for (const char8_t* folder : {u8"plain", u8"Program Files (x86)/SSF2T HD Remix",
                                  u8"\u00C1rea de Trabalho/Vers\u00E3o \u00E7\u00E3o",
                                  u8"\u30B2\u30FC\u30E0 \u0418\u0433\u0440\u0430 \u6E38\u620F"}) {
      const fs::path install = work / "licensed" / folder;
      MakeInstall(install);
      ClearLicense();
      EXPECT(ssf2t::CheckGameFiles(install).state == ssf2t::GameFiles::kReady, "the install is ready");
      EXPECT(StartsFull(install), kLicensedRuns);
    }

    const fs::path settings_folder = work / fs::path(u8"Op\u00E7\u00F5es");
    fs::create_directories(settings_folder);
    const fs::path file = settings_folder / "ssf2t_hd_remix.toml";
    const fs::path good = work / "licensed" / "plain";
    for (const char* text : {"", "license_mask = 0\n", "license_mask = \"x\"\n", "license_mask = [\n"}) {
      ClearLicense();
      if (*text) WriteBytes(file, text);
      else fs::remove(file);
      ssf2t::LoadSettingsFile(file, rex::SettingLayer::kTitle);
      EXPECT(StartsFull(good), kLicensedRuns);
    }

    for (const auto& [record, licensed] : {std::pair{"license_mask=1\n", true}, std::pair{"license_mask=0\n", false},
                                           std::pair{" License_Mask = 0\r\n", false},
                                           std::pair{"\xEF\xBB\xBFlicense_mask=0\n", false},
                                           std::pair{"damaged\n", true}}) {
      WriteBytes(good / ssf2t::kLicenseRecord, record);
      ClearLicense();
      if (licensed) EXPECT(StartsFull(good), kLicensedRuns);
      else EXPECT(!StartsFull(good), kNotReadyRefused);
    }
    fs::remove(good / ssf2t::kLicenseRecord);

    const std::string xex = ReadBytes(Game() / "default.xex");
    std::string corrupt = xex;
    corrupt[corrupt.size() / 2] ^= 0x5A;
    const fs::path invalid = work / "invalid";
    const auto folder = [&](const char* name) {
      fs::create_directories(invalid / name);
      return invalid / name;
    };
    folder("empty");
    WriteBytes(folder("corrupt_exe") / "default.xex", corrupt);
    LinkFile(Game() / "flog_x360.fpg", invalid / "corrupt_exe" / "flog_x360.fpg");
    WriteBytes(folder("wrong_archive") / "default.xex", xex);
    WriteBytes(invalid / "wrong_archive" / "flog_x360.fpg", "not the archive");
    WriteBytes(folder("wrong_update") / "default.xex", xex);
    LinkFile(Game() / "flog_x360.fpg", invalid / "wrong_update" / "flog_x360.fpg");
    WriteBytes(invalid / "wrong_update" / "default.xexp", "not the update");
    WriteBytes(folder("update_only") / "default.xexp", "not the update");
    WriteBytes(file, "license_mask = 1\n");
    for (const char* name : {"empty", "corrupt_exe", "wrong_archive", "wrong_update", "update_only"}) {
      ClearLicense();
      ssf2t::LoadSettingsFile(file, rex::SettingLayer::kTitle);
      EXPECT(ssf2t::CheckGameFiles(invalid / name).state != ssf2t::GameFiles::kReady, "a damaged install is not ready");
      EXPECT(!StartsFull(invalid / name), kNotReadyRefused);
    }
    ClearLicense();
    StartsFull(good);
  }

  std::string GuestText(uint32_t address, size_t capacity) const {
    const char* text = reinterpret_cast<const char*>(base + address);
    return std::string(text, strnlen(text, capacity));
  }

  // The popup the player sees, then dismisses; empty when none was raised.
  std::string TakePopup() {
    const std::string title = GuestText(build.error_title, ssf2t::kErrorTitleBytes);
    std::memset(base + build.error_title, 0, ssf2t::kErrorTitleBytes);
    ssf2t::StoreBE32(base, build.error_level, 0);
    return title;
  }

  void SetOnline(bool on) { CHECK(ssf2t::Settings().online_enabled.Set(on).has_value()); }

  bool SignIn() {
    TakePopup();
    return Call(build.request_online_sign_in, {1}) != 0;
  }

  void Cut(Player& player) {
    player.down = true;
    CHECK(WaitFor([&] { return !player.SignedIn(); }));
  }

  void Restore(Player& player) {
    player.down = false;
    CHECK(WaitFor([&] {
      if (player.SignedIn()) return true;
      g_clock_offset = g_clock_offset.load() + 61.0;
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      return player.SignedIn();
    }, 20.0));
  }

  void SignInGate() {
    std::printf("RequestOnlineSignIn: online off, service away, service back\n");
    SetOnline(false);
    CHECK(!SignIn());
    CHECK(TakePopup() == ssf2t::Tr(ssf2t::kOnlineOffTitle));
    SetOnline(true);
    Cut(*guest);
    CHECK(!SignIn());
    CHECK(TakePopup() == ssf2t::Tr(ssf2t::kOnlineUnavailableTitle));
    Restore(*guest);
    const int starts = g_net_starts;
    CHECK(SignIn());
    CHECK(TakePopup().empty());
    EXPECT(g_net_starts == starts + 1, "the game's own sign-in checks pass and its netcode starts");
    g_net_start_result = 1;
    EXPECT(!SignIn(), "the game's own network refusal still refuses");
    g_net_start_result = 0;
    Cut(*guest);
    CHECK(!SignIn());
    Restore(*guest);
    CHECK(SignIn());
  }

  void Natives(ssf2t::test::MenuFlow& menus, bool& save_busy) {
    menus.natives["IsFullVersion"] = [this](const std::string&) { return GuestFullVersion(); };
    menus.natives["RequestOnlineSignIn"] = [this](const std::string& argument) {
      return Call(build.request_online_sign_in, {uint32_t(std::atoi(argument.c_str()))}) != 0;
    };
    menus.natives["SetInOnlineZone"] = [this](const std::string& argument) {
      Call(build.set_in_online_zone, {uint32_t(std::atoi(argument.c_str()))});
      return false;
    };
    menus.natives["BuyFullVersion"] = [this](const std::string&) { return Call(build.buy_full_version) != 0; };
    menus.natives["SaveOperationInProgress"] = [&save_busy](const std::string&) { return save_busy; };
    menus.natives["HasAcceptedInvitationToGame"] = [this](const std::string&) { return invite_delivered; };
    for (const char* no : {"SetControllerMask", "IsPS3", "IsTradeshow", "ShouldExitToMainMenu", "IsNewlyPressedPF", "UIScreen_IsTop",
                           "UIActivationGrid_GetCurrentIndex", "UIElement_IsUIAnimPlaying", "UIElement_GetPosX",
                           "UIElement_GetColor_FloatsA", "GetErrorLevel"}) {
      menus.natives[no] = [](const std::string&) { return false; };
    }
  }

  static bool Offered(const ssf2t::test::MenuFlow& menus) {
    return menus.Called("UIScreen_Push(Upsell)") || menus.Called("BuyFullVersion()");
  }

  // Online Match on the multiplayer menu; true when the game's flow entered its Player Match screens.
  bool OnlineMatch(const char* signal = "accept_PlayerMatch") {
    TakePopup();
    bool save_busy = false;
    // The lobby screens need a running title, so the walk ends where they would be pushed.
    auto up_to_lobby = Flows();
    up_to_lobby.erase("player_match_fsm");
    ssf2t::test::MenuFlow menus(up_to_lobby);
    Natives(menus, save_busy);
    menus.Start("multiplayer_game_fsm", "multiplayer_game_fsm_MultiplayerGame_control_i000");
    menus.Send(signal);
    if (!menus.error().empty()) std::printf("  menu: %s\n", menus.error().c_str());
    CHECK(menus.error().empty());
    EXPECT(!Offered(menus), kNoPurchase);
    const bool entered = menus.Called("GameFlowPush(player_match_fsm)");
    if (entered) Call(build.set_in_online_zone, {0});
    return entered;
  }

  void ExitGame(const char* answer) {
    bool save_busy = false;
    ssf2t::test::MenuFlow menus(documents);
    Natives(menus, save_busy);
    menus.Start("gameflow_fsm", "gameflow_fsm_Main_Menu_control_i000");
    CHECK(menus.Send("accept_ReturnToArcade"));
    CHECK(menus.Send("outro_screen_transition_done"));
    if (!menus.error().empty()) std::printf("  menu: %s\n", menus.error().c_str());
    std::printf("  exit ends in %s\n", menus.state().c_str());
    CHECK(menus.error().empty());
    EXPECT(menus.state() == "upsell_fsm_Confirm_Leaving_i000", "Exit Game asks to confirm");
    EXPECT(menus.Called("SetPopupTitle(exitgame_title)") && !Offered(menus), "Exit Game asks to confirm");
    CHECK(menus.Send(answer));
    const bool left = menus.Visited("upsell_fsm_OpenBeta_i000");
    EXPECT(left == (std::string(answer) == "accept_Yes"), "the answer decides whether the game is left");
    EXPECT(!Offered(menus), "Exit Game asks to confirm");
  }

  void MenuRoutes() {
    std::printf("the game's menus: Online Match and Exit Game\n");
    SetOnline(true);
    Restore(*guest);
    EXPECT(OnlineMatch(), kOnlineMatchReached);
    SetOnline(false);
    CHECK(!OnlineMatch());
    CHECK(TakePopup() == ssf2t::Tr(ssf2t::kOnlineOffTitle));
    SetOnline(true);
    Cut(*guest);
    CHECK(!OnlineMatch());
    CHECK(TakePopup() == ssf2t::Tr(ssf2t::kOnlineUnavailableTitle));
    Restore(*guest);
    EXPECT(OnlineMatch(), kOnlineMatchReached);
    ExitGame("accept_Yes");
    ExitGame("accept_No");
    ReturnToMenu();

    const fs::path install = work / "licensed" / "plain";
    WriteBytes(install / ssf2t::kLicenseRecord, "license_mask=0\n");
    CHECK(!StartsFull(install));
    LoseLicense();
    CHECK(!OnlineMatch());
    ExitGame("accept_Yes");
    ExitGame("accept_No");
    fs::remove(install / ssf2t::kLicenseRecord);
    CHECK(StartsFull(install));
    EXPECT(OnlineMatch(), kOnlineMatchReached);
  }

  // Main menu, multiplayer, Online Match, out to the main menu and in again, in one walk of the game's flows.
  void ReturnToMenu() {
    bool save_busy = false;
    bool leaving = false;
    auto up_to_lobby = documents;
    up_to_lobby.erase("player_match_fsm");
    ssf2t::test::MenuFlow menus(up_to_lobby);
    Natives(menus, save_busy);
    menus.natives["ShouldExitToMainMenu"] = [&leaving](const std::string&) { return leaving; };
    std::vector<std::string> screens{"MainMenu"};
    menus.natives["UIScreen_Push"] = [&screens](const std::string& screen) {
      screens.push_back(screen);
      return true;
    };
    menus.natives["UIScreen_Pop"] = [&screens](const std::string&) {
      if (screens.size() > 1) screens.pop_back();
      return true;
    };
    menus.natives["UIScreen_IsTop"] = [&screens](const std::string& screen) { return screens.back() == screen; };
    menus.natives["UIScreen_IsOnStack"] = [&screens](const std::string& screen) {
      return std::find(screens.begin(), screens.end(), screen) != screens.end();
    };
    menus.Start("gameflow_fsm", "gameflow_fsm_Main_Menu_control_i000");
    for (int visit = 0; visit < 3; ++visit) {
      const std::string main_menu = menus.state();
      leaving = false;
      CHECK(menus.Send("accept_MultiplayerGame"));
      EXPECT(menus.Send("accept_PlayerMatch") && menus.Called("GameFlowPush(player_match_fsm)"),
             "Online Match opens again after returning to the menu");
      Call(build.set_in_online_zone, {0});
      leaving = true;
      // Settled once a frame, as the game does: popping to the main menu takes one screen at a time.
      for (int frame = 0; frame < 8; ++frame) menus.Settle();
      if (!menus.error().empty()) std::printf("  menu: %s\n", menus.error().c_str());
      std::printf("  back in %s\n", menus.state().c_str());
      EXPECT(menus.state() == "gameflow_fsm_Main_Menu_control_i000", "the menus return to the main menu");
      CHECK(menus.error().empty() && !Offered(menus));
    }
  }

  void Verdicts() {
    std::printf("Connection test Ready, Limited and Failed never block PLAY or Online Match\n");
    SetOnline(true);
    for (int verdict = 0; verdict < 3; ++verdict) {
      guest->verdict = verdict;
      LauncherSettings launcher;
      launcher.Set(ssf2t::kOnlineEnabledSetting, "true");
      EXPECT(ssf2t::ConnectionTestNeeded(launcher, false), "PLAY waits for a first Connection test");
      const int before = guest->snapshot().tests_finished;
      guest->service->TestConnection();
      CHECK(WaitFor([&] { return guest->snapshot().tests_finished > before; }));
      const online::Snapshot now = guest->snapshot();
      CHECK(now.test && now.test->ready == (verdict == 0));
      if (now.test) std::printf("  verdict: %s\n", now.test->verdict.c_str());
      CHECK(ssf2t::RecordConnectionTest(launcher, {}));
      EXPECT(!ssf2t::ConnectionTestNeeded(launcher, false), "any finished Connection test unlocks PLAY");
      CHECK(SignIn());
      EXPECT(OnlineMatch(), kOnlineMatchReached);
    }
  }

  std::string Hosted(Player& player) {
    WaitFor([&] { return !player.snapshot().player_match.session.empty(); });
    return player.snapshot().player_match.session;
  }

  // XSessionCreate as the game calls it; `info` is filled for a join.
  void GuestSession(uint32_t flags, uint32_t info) {
    const uint32_t out = Alloc(128);
    Call(build.session_create, {flags, 0, 2, 0, out, info ? info : out + 16, 0, out + 96});
  }

  void GuestLeaves() {
    Call(build.session_leave_local, {0, 1, Alloc(16), 0});
    Call(build.session_delete, {0, 0});
    guest->service->LeaveMatch();
  }

  // XSessionSearchEx with an overlapped, polled as the game does; returns the sessions found.
  std::vector<std::pair<std::string, uint32_t>> GuestSearch() {
    constexpr uint32_t kMax = 4;
    constexpr uint32_t kCapacity = ssf2t::kSearchHeaderBytes + kMax * ssf2t::kSearchBytesPerResult;
    const uint32_t results = Alloc(kCapacity);
    const uint32_t size = Alloc(4);
    const uint32_t overlapped = Alloc(28);
    ssf2t::StoreBE32(base, size, kCapacity);
    const uint32_t status = Call(build.session_search, {0, 0, kMax, 1, 0, 0, 0, 0},
                                 {{84, size}, {92, results}, {100, overlapped}});
    if (status == ssf2t::kErrorIoPending) {
      CHECK(WaitFor([&] { return ssf2t::LoadBE32(base, overlapped) != ssf2t::kErrorIoPending; }));
    }
    std::vector<std::pair<std::string, uint32_t>> found;
    const uint32_t count = std::min(ssf2t::LoadBE32(base, results), kMax);
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t info = results + ssf2t::kSearchHeaderBytes + i * 92;
      found.push_back({ssf2t::SessionIdText(base + info), info});
    }
    return found;
  }

  bool Paired(online::MatchTransport transport) {
    if (!WaitFor([&] { return guest->service->Assignment() && peer->service->Assignment(); }, 15.0)) return false;
    return WaitFor([&] {
      const auto a = guest->snapshot().match;
      const auto b = peer->snapshot().match;
      return a && b && a->transport == transport && b->transport == transport;
    }, 15.0);
  }

  void Unpair() {
    GuestLeaves();
    peer->service->LeaveMatch();
    peer->service->CancelPlayerMatch();
    CHECK(WaitFor([&] { return !guest->service->Assignment() && !peer->service->Assignment(); }));
  }

  bool Drive(FightSide& a, FightSide& b, const std::function<bool()>& done) {
    return WaitFor(
        [&] {
          a.session.Poll(Millis());
          b.session.Poll(Millis());
          return done();
        },
        15.0);
  }

  // Two fights in a row on the session and rollback core, over whatever the service assigned: both sides must compute
  // the same states from the inputs they sent each other.
  bool PlayFights(online::MatchTransport transport) {
    constexpr uint32_t kFrames = 60;
    const bool relay = transport == online::MatchTransport::kRelay;
    Player* players[2] = {guest.get(), peer.get()};
    std::unique_ptr<FightSide> sides[2];
    const uint32_t session = netplay::MatchSessionId(1, Millis());
    for (int i = 0; i < 2; ++i) {
      const auto assignment = players[i]->service->Assignment();
      uint32_t address = 0;
      if (!assignment || assignment->relay != relay ||
          !netplay::UsableAddress(netplay::ParsePeerAddress(assignment->peer_ip, address))) {
        return false;
      }
      netplay::SessionConfig config;
      config.role = assignment->host ? netplay::Role::kHost : netplay::Role::kJoin;
      config.guest = Update() ? netplay::GuestId::kTitleUpdate023 : netplay::GuestId::kBase013;
      config.peer = {address, assignment->peer_port};
      config.session_id = session;
      config.nonce = uint32_t(Millis()) + uint32_t(i);
      sides[i] = std::make_unique<FightSide>(players[i]->socket, config);
      sides[i]->session.Start(Millis());
    }
    FightSide& a = *sides[0];
    FightSide& b = *sides[1];
    const auto both = [&](netplay::SessionState state) {
      return a.session.state() == state && b.session.state() == state;
    };
    const auto link = [&](online::NetplayLink state) {
      for (Player* player : players) player->service->SetNetplayLink(state, std::nullopt);
    };
    if (!Drive(a, b, [&] { return both(netplay::SessionState::kConnected); })) return false;
    link(online::NetplayLink::kConnected);

    bool played = true;
    for (int fight = 0; fight < 2 && played; ++fight) {
      a.session.SetLocalReady(true, Millis());
      b.session.SetLocalReady(true, Millis());
      ToyFight states[2];
      played = Drive(a, b, [&] { return a.session.ReadyToBeginFight() && b.session.ReadyToBeginFight(); }) &&
               a.session.BeginFight(states[0], Millis()) && b.session.BeginFight(states[1], Millis());
      if (!played) break;
      link(online::NetplayLink::kFighting);
      uint32_t tick = 0;
      played = WaitFor(
          [&] {
            ++tick;
            a.session.RunFrame(netplay::InputWord((tick * 7 + 1) & 0x0FFF), Millis());
            b.session.RunFrame(netplay::InputWord((tick * 13 + 5) & 0x0FFF), Millis());
            return a.session.core()->confirmed_frame() >= kFrames && b.session.core()->confirmed_frame() >= kFrames;
          },
          15.0);
      for (uint32_t frame = 0; played && frame < kFrames; ++frame) {
        played = states[0].history.count(frame) && states[0].history[frame] == states[1].history[frame];
      }
      played = played && !a.session.core()->desync() && !b.session.core()->desync();
      a.session.SetLocalReady(false, Millis());
      b.session.SetLocalReady(false, Millis());
      played = played && Drive(a, b, [&] { return both(netplay::SessionState::kConnected); });
      link(online::NetplayLink::kConnected);
    }

    for (Player* player : players) {
      const netplay::MatchTraffic traffic = player->socket.traffic();
      std::printf("  %s traffic: relay_tx=%llu relay_rx=%llu udp_rx=%llu rejected=%llu\n", relay ? "relay" : "direct",
                  static_cast<unsigned long long>(traffic.relay_tx_packets),
                  static_cast<unsigned long long>(traffic.relay_rx_packets),
                  static_cast<unsigned long long>(traffic.udp_rx_packets),
                  static_cast<unsigned long long>(traffic.relay_rejected));
      played = played && !traffic.relay_rejected &&
               (relay ? traffic.relay_tx_packets >= kFrames && traffic.relay_rx_packets >= kFrames
                      : !traffic.relay_tx_packets && traffic.udp_rx_packets >= kFrames);
    }
    a.session.Stop(Millis());
    b.session.Stop(Millis());
    const bool reported = guest->SignedIn() && peer->SignedIn();
    const size_t guest_mark = guest->LogSize(), peer_mark = peer->LogSize();
    link(online::NetplayLink::kNone);
    // Leaving before the service has both reports would get the slower one refused for a match already over.
    if (reported) {
      CHECK(WaitFor([&] {
        return guest->Logged(guest_mark, "online peer ready=false") && peer->Logged(peer_mark, "online peer ready=false");
      }));
    }
    return played;
  }

  // The friend hosts; the game finds the match in its own search and joins it.
  bool JoinFriendsMatch(online::MatchTransport transport) {
    peer->service->HostPlayerMatch({{"rounds", 2}});
    const std::string theirs = Hosted(*peer);
    CHECK(!theirs.empty());
    uint32_t info = 0;
    EXPECT(WaitFor([&] {
             for (const auto& [session, at] : GuestSearch()) {
               if (session == theirs) info = at;
             }
             return info != 0;
           }), "the game's search finds a friend's match");
    if (!info) return false;
    GuestSession(0, info);
    const bool paired = Paired(transport);
    EXPECT(paired, "searched match connects");
    CHECK(guest->service->Assignment() && !guest->service->Assignment()->host);
    return paired;
  }

  void CreateAndSearch(online::MatchTransport transport) {
    GuestSession(ssf2t::kSessionCreateHost, 0);
    const std::string mine = Hosted(*guest);
    EXPECT(!mine.empty(), "the game's created match is advertised");
    peer->service->SetPlayerMatchSearch(true);
    EXPECT(WaitFor([&] {
             for (const auto& ad : peer->service->PlayerMatchResults()) {
               if (ad.session == mine) return true;
             }
             return false;
           }), "a friend finds the game's match");
    EXPECT(peer->service->JoinPlayerMatch(mine), "a friend joins the game's match");
    EXPECT(Paired(transport), "created match connects");
    EXPECT(PlayFights(transport), "a created match carries both players' inputs");
    peer->service->SetPlayerMatchSearch(false);
    Unpair();

    if (!JoinFriendsMatch(transport)) return;
    EXPECT(PlayFights(transport), "a searched match carries both players' inputs");
    Unpair();
  }

  bool PeerLost(Player& player) {
    const auto match = player.snapshot().match;
    return match && match->peer_lost;
  }

  void Resume() {
    std::printf("a match survives a lost connection to the service and resumes\n");
    if (!JoinFriendsMatch(online::MatchTransport::kDirect)) return;
    const size_t mark = guest->LogSize();
    Cut(*guest);
    EXPECT(WaitFor([&] { return PeerLost(*peer); }), "the peer is told of the lost connection");
    EXPECT(PlayFights(online::MatchTransport::kDirect), "a direct match plays on while the service is away");
    Restore(*guest);
    EXPECT(WaitFor([&] { return guest->Logged(mark, "online match resumed"); }), "the match is resumed");
    EXPECT(WaitFor([&] { return !PeerLost(*peer) && peer->snapshot().match.has_value(); }), "the peer sees the return");
    EXPECT(PlayFights(online::MatchTransport::kDirect), "the resumed match carries both players' inputs");
    Unpair();
  }

  void BlockDirectPath(bool blocked) {
    for (Player* player : {guest.get(), peer.get()}) player->dead_port = blocked ? dead_end.bound_port() : 0;
  }

  void Relay() {
    std::printf("no direct path: the match is relayed\n");
    CHECK(dead_end.is_open() || dead_end.Open(0, true));
    BlockDirectPath(true);
    const size_t guest_mark = guest->LogSize(), peer_mark = peer->LogSize();
    CreateAndSearch(online::MatchTransport::kRelay);
    for (const auto& [player, mark] : {std::pair{guest.get(), guest_mark}, std::pair{peer.get(), peer_mark}}) {
      EXPECT(player->Logged(mark, "reason=no_punch_answer"), "the relay follows a direct path that was tried");
      EXPECT(player->Logged(mark, "transport selected=relay"), "the relay is selected");
      EXPECT(!player->Logged(mark, "peer_endpoint_missing"), "both endpoints reach the other side");
    }

    std::printf("a lost relay ends the match, and the next one works without a restart\n");
    if (!JoinFriendsMatch(online::MatchTransport::kRelay)) return;
    EXPECT(PlayFights(online::MatchTransport::kRelay), "the relayed match carries both players' inputs");
    const int refused = g_refused;
    Cut(*guest);
    EXPECT(WaitFor([&] { return !peer->service->Assignment() && !peer->snapshot().match; }, 20.0),
           "a lost relay ends the match for the player who stayed");
    Restore(*guest);
    EXPECT(WaitFor([&] { return !guest->service->Assignment() && !guest->snapshot().match; }, 20.0),
           "and for the player who dropped");
    // Resuming a match the other player already left is refused, by design.
    g_refused = refused;
    Unpair();
    BlockDirectPath(false);
    if (JoinFriendsMatch(online::MatchTransport::kDirect)) {
      EXPECT(PlayFights(online::MatchTransport::kDirect), "the next match carries both players' inputs");
      Unpair();
    }
  }

  bool FriendFinds(const std::string& session) {
    return WaitFor([&] {
      for (const auto& ad : peer->service->PlayerMatchResults()) {
        if (ad.session == session) return true;
      }
      return false;
    });
  }

  // The friend's connection drops while the game's own lobby waits for the match; then the friend tries again.
  void LobbyOutlivesAFailedMatch() {
    std::printf("the game's lobby outlives a match that never connected\n");
    CHECK(dead_end.is_open() || dead_end.Open(0, true));
    BlockDirectPath(true);
    GuestSession(ssf2t::kSessionCreateHost, 0);
    const std::string first = Hosted(*guest);
    peer->service->SetPlayerMatchSearch(true);
    EXPECT(FriendFinds(first) && peer->service->JoinPlayerMatch(first), "a friend joins the game's match");
    CHECK(WaitFor([&] { return guest->snapshot().match.has_value(); }));
    Cut(*peer);
    EXPECT(WaitFor([&] { return !peer->snapshot().match; }, 20.0), "a match that cannot connect ends for both");
    BlockDirectPath(false);
    // The service holds a seat that was never used: the host is freed when the friend returns without the match.
    Restore(*peer);
    EXPECT(WaitFor([&] { return !guest->snapshot().match; }, 20.0), "a match that cannot connect ends for both");
    const std::string again = Hosted(*guest);
    peer->service->SetPlayerMatchSearch(true);
    EXPECT(!again.empty() && FriendFinds(again) && peer->service->JoinPlayerMatch(again), "the friend finds the same lobby again");
    EXPECT(Paired(online::MatchTransport::kDirect) && PlayFights(online::MatchTransport::kDirect), "the second try carries both players' inputs");
    peer->service->SetPlayerMatchSearch(false);
    Unpair();
    EXPECT(OnlineMatch(), kOnlineMatchReached);
  }

  // The player leaves the friend's lobby while the service still answers the join.
  void LeavingWhileJoining() {
    std::printf("a lobby the game left opens no match\n");
    peer->service->HostPlayerMatch({{"rounds", 2}});
    const std::string theirs = Hosted(*peer);
    uint32_t info = 0;
    CHECK(WaitFor([&] {
      for (const auto& [session, at] : GuestSearch()) {
        if (session == theirs) info = at;
      }
      return info != 0;
    }));
    if (!info) return;
    guest->held = true;
    GuestSession(0, info);
    CHECK(WaitFor([&] { return peer->snapshot().match.has_value(); }));
    GuestLeaves();
    guest->held = false;
    bool opened = false;
    const bool offered = WaitFor([&] {
      opened = opened || guest->snapshot().match.has_value();
      const online::Snapshot friends = peer->snapshot();
      return !friends.match && !friends.player_match.session.empty() && friends.player_match.session != theirs;
    });
    EXPECT(offered && !opened, "a lobby the game left opens no match");
    if (JoinFriendsMatch(online::MatchTransport::kDirect)) {
      EXPECT(PlayFights(online::MatchTransport::kDirect), "the next match carries both players' inputs");
    }
    Unpair();
    EXPECT(OnlineMatch(), kOnlineMatchReached);
  }

  void ListenForInvites() {
    constexpr uint64_t kLiveNotifications = 2;
    const auto listener = REX_RUNTIME()->GetNotificationBroadcaster().AddNotifyListener(kLiveNotifications, 1);
    CHECK(listener.has_value());
    if (listener) invite_listener = uint32_t(*listener);
    InvitesHeard();
  }

  // How often the game was told of an accepted invite since the last call.
  int InvitesHeard() {
    const uint32_t out = Alloc(8);
    int heard = 0;
    while (Call(__imp__XNotifyGetNext, {invite_listener, 0, out, out + 4})) {
      heard += ssf2t::LoadBE32(base, out) == ssf2t::kInviteAcceptedNotification;
    }
    return heard;
  }

  // The game reads the invite it was told of and joins; true when both players' fights work.
  bool JoinInvited(const std::string& session) {
    const uint32_t info = Alloc(128);
    if (Call(build.invite_info, {0, info}) != 0 || ssf2t::SessionIdText(base + info + 20) != session) return false;
    GuestLeaves();
    Call(build.set_in_online_zone, {0});
    GuestSession(0, info + 20);
    const bool played = Paired(online::MatchTransport::kDirect) && PlayFights(online::MatchTransport::kDirect);
    Unpair();
    ssf2t::EndMatchInput("test");
    return played;
  }

  // Accepted while the game still starts, and again while the service is away: the game hears of it when it can join.
  void InvitesTheGameCannotTakeYet() {
    constexpr char kHeard[] = "the game hears of an accepted invite once it can join";
    std::printf("an invite accepted before the game runs, and one accepted as the connection drops\n");
    for (const bool starting : {true, false}) {
      const auto invite = Invited();
      const auto ad = invite ? guest->service->AcceptInvite(invite->id) : std::nullopt;
      EXPECT(ad.has_value(), "the invite is accepted");
      if (!ad) return;
      ssf2t::DeliverAcceptedInvite(*ad, ssf2t::InputSource::kController);
      if (starting) {
        EXPECT(InvitesHeard() == 0, kHeard);
      } else {
        EXPECT(InvitesHeard() == 1, kHeard);
        Cut(*guest);
        const uint32_t info = Alloc(128);
        Call(build.invite_info, {0, info});
        EXPECT(ssf2t::SessionIdText(base + info + 20) != ad->session, kHeard);
        Press(0);
        EXPECT(InvitesHeard() == 0, kHeard);
        Restore(*guest);
      }
      Press(0);
      EXPECT(InvitesHeard() == 1, kHeard);
      EXPECT(JoinInvited(ad->session), "the invited match carries both players' inputs");
    }
  }

  // The game waits in a lobby of its own and both friends accept each other's invite, this one first.
  std::optional<online::PlayerMatchAd> CrossInvites() {
    GuestSession(ssf2t::kSessionCreateHost, 0);
    CHECK(!Hosted(*guest).empty());
    const auto mine = Invited();
    CHECK(mine && guest->service->SendInvite(peer->id));
    CHECK(WaitFor([&] { return !peer->service->Invites().empty(); }));
    if (!mine || peer->service->Invites().empty()) return std::nullopt;
    const std::string theirs = peer->service->Invites().back().id;
    peer->held = true;
    CHECK(!guest->service->AcceptInvite(mine->id));
    std::optional<online::PlayerMatchAd> won;
    WaitFor([&] { return (won = guest->service->TakeReservedInvite()).has_value(); });
    CHECK(!peer->service->AcceptInvite(theirs));
    peer->held = false;
    CHECK(WaitFor([&] { return peer->snapshot().match.has_value(); }));
    return won;
  }

  void InvitesThatCross() {
    constexpr char kCrossed[] = "the game reaches the one match of two crossed invites";
    constexpr char kDeclined[] = "both lobbies are open again when the game declines a crossed invite";
    std::printf("two friends accept each other's invite: joined, then declined in the game\n");
    for (const bool joins : {true, false}) {
      const auto won = CrossInvites();
      EXPECT(won.has_value(), kCrossed);
      if (!won) return;
      InvitesHeard();
      ssf2t::DeliverAcceptedInvite(*won, ssf2t::InputSource::kController);
      EXPECT(InvitesHeard() == 1 && !guest->service->Assignment(), kCrossed);
      if (joins) {
        EXPECT(JoinInvited(won->session), kCrossed);
        continue;
      }
      // The game declines the invite it has read.
      CHECK(Call(build.invite_info, {0, Alloc(128)}) == 0);
      ssf2t::StoreBE32(base, InviteFlag(), 1);
      Call(build.decline_invite, {build.net_manager});
      EXPECT(!Hosted(*guest).empty() && !Hosted(*peer).empty() && !guest->snapshot().match && !peer->snapshot().match, kDeclined);
      Unpair();
      ssf2t::EndMatchInput("test");
    }
  }

  void TwoFriends() {
    const fs::path install = work / "licensed" / "plain";
    if (!fs::exists(install)) MakeInstall(install);
    CHECK(StartsFull(install));
    CHECK(BecomeFriends(*guest, *peer));
    Restore(*guest);
    ListenForInvites();
    InvitesTheGameCannotTakeYet();
    InvitesThatCross();
    EXPECT(OnlineMatch(), kOnlineMatchReached);
    LobbyOutlivesAFailedMatch();
    LeavingWhileJoining();
    EXPECT(g_marketplace == 0, kNoMarketplace);
  }

  std::optional<online::Invite> Invited() {
    peer->service->HostPlayerMatch({});
    if (Hosted(*peer).empty()) return std::nullopt;
    if (!WaitFor([&] { return peer->service->SendInvite(guest->id); })) return std::nullopt;
    if (!WaitFor([&] { return !guest->service->Invites().empty(); })) return std::nullopt;
    return guest->service->Invites().back();
  }

  void Invites() {
    std::printf("invitations: decline, accept by controller, accept by keyboard\n");
    if (const auto invite = Invited(); invite) {
      guest->service->DeclineInvite(invite->id);
      EXPECT(WaitFor([&] { return guest->service->Invites().empty(); }), "a declined invite is gone");
      CHECK(!guest->service->Assignment() && !peer->service->Assignment());
    } else {
      EXPECT(false, "an invite arrives");
    }
    peer->service->CancelPlayerMatch();
    CHECK(WaitFor([&] { return peer->snapshot().player_match.session.empty(); }));

    for (const ssf2t::InputSource source : {ssf2t::InputSource::kController, ssf2t::InputSource::kKeyboard}) {
      const auto invite = Invited();
      EXPECT(invite.has_value(), "an invite arrives");
      if (!invite) return;
      const uint32_t user = source == ssf2t::InputSource::kController ? 1 : 0;
      Press(user);
      const auto ad = guest->service->AcceptInvite(invite->id);
      EXPECT(ad.has_value(), "the invite is accepted");
      if (!ad) return;
      ssf2t::DeliverAcceptedInvite(*ad, source);
      EXPECT(ssf2t::MatchInputUser() == int32_t(user), "the accepting device keeps the menus");
      const uint32_t info = Alloc(128);
      EXPECT(Call(build.invite_info, {user, info}) == 0, "the game reads the accepted invite");
      CHECK(ssf2t::SessionIdText(base + info + 20) == ad->session);
      invite_delivered = true;
      EXPECT(OnlineMatch("HasAcceptedInvitationToGame();"), kOnlineMatchReached);
      invite_delivered = false;
      GuestSession(0, info + 20);
      EXPECT(Paired(online::MatchTransport::kDirect), "the invited match connects");
      EXPECT(PlayFights(online::MatchTransport::kDirect), "the invited match carries both players' inputs");
      Unpair();
      ssf2t::EndMatchInput("test");
    }

    if (const auto invite = Invited(); invite) {
      const auto ad = guest->service->AcceptInvite(invite->id);
      CHECK(ad.has_value());
      if (ad) ssf2t::DeliverAcceptedInvite(*ad, ssf2t::InputSource::kController);
      const uint32_t flag = build.net_manager + ssf2t::kAcceptedInviteOffset;
      ssf2t::StoreBE32(base, flag, 1);
      Call(build.decline_invite, {build.net_manager});
      EXPECT(ssf2t::LoadBE32(base, flag) == 0, "declining in the game clears the invite");
      CHECK(!guest->service->Assignment());
    }
    peer->service->CancelPlayerMatch();
  }

  void Press(uint32_t user) {
    const uint32_t state = Alloc(16);
    g_pads_connected = 0xF;
    for (uint32_t i = 0; i < 4; ++i) g_pad_buttons[i] = 0;
    for (uint32_t i = 0; i < 4; ++i) Call(build.input_get_state, {i, state});
    g_pad_buttons[user] = 0x1000;
    for (uint32_t i = 0; i < 4; ++i) Call(build.input_get_state, {i, state});
    g_pad_buttons[user] = 0;
  }

  void Input() {
    std::printf("the device that chose Online Match drives it\n");
    SetOnline(true);
    for (const uint32_t user : {0u, 1u, 3u}) {
      ssf2t::EndMatchInput("test");
      ssf2t::StoreBE32(base, build.user_index, user);
      Press(user);
      CHECK(SignIn());
      EXPECT(ssf2t::MatchInputUser() == int32_t(user), "the choosing device keeps the menus");
    }
    ssf2t::EndMatchInput("test");
    ssf2t::StoreBE32(base, build.user_index, 0);
  }

  uint32_t InviteFlag() const { return build.net_manager + ssf2t::kAcceptedInviteOffset; }

  std::unique_ptr<Menus> MainMenu() { return MainMenu(Flows()); }

  std::unique_ptr<Menus> MainMenu(std::map<std::string, std::string> flows) {
    flows.erase("player_match_fsm");
    auto menus = std::make_unique<Menus>(std::move(flows));
    Menus& m = *menus;
    Natives(m.flow, m.save_busy);
    auto& natives = m.flow.natives;
    const auto level = [this] { return int(Call(build.get_error_level)); };
    m.flow.numbers["GetErrorLevel"] = level;
    // The game's HandleError drives the UI's screen manager, which needs a running title.
    natives["HandleError"] = [this](const std::string&) {
      TakePopup();
      return false;
    };
    natives["HasAcceptedInvitationToGame"] = [this](const std::string&) { return Call(build.has_invite) != 0; };
    natives["RequestOnlineSignIn"] = [this](const std::string& argument) {
      return Call(build.request_online_sign_in, {uint32_t(std::atoi(argument.c_str()))}) != 0;
    };
    natives["BuyFullVersion"] = [this](const std::string&) {
      Call(build.buy_full_version);
      return false;
    };
    natives["IsNewlyPressedPF"] = [&m](const std::string& button) {
      if (m.pressed.empty() || button != m.pressed + ",0") return false;
      m.pressed.clear();
      return true;
    };
    natives["ShouldExitToMainMenu"] = [&m](const std::string&) { return m.leaving; };
    natives["ExitToMainMenu"] = [&m](const std::string& on) {
      m.leaving = on == "true";
      return false;
    };
    natives["UIScreen_Push"] = [&m](const std::string& screen) {
      m.screens.push_back(screen);
      return true;
    };
    natives["UIScreen_Pop"] = [&m](const std::string&) {
      if (!m.screens.empty()) m.screens.pop_back();
      return true;
    };
    natives["UIScreen_ClearStack"] = [&m](const std::string&) {
      m.screens.clear();
      return true;
    };
    natives["UIScreen_IsTop"] = [&m](const std::string& screen) {
      return !m.screens.empty() && m.screens.back() == screen;
    };
    natives["UIScreen_IsOnStack"] = [&m](const std::string& screen) {
      return std::ranges::find(m.screens, screen) != m.screens.end();
    };
    for (const char* no : {"GameFlowIsOnStack", "HasAcceptedTournamentInvitationToGame", "IsDebugBuild"}) {
      natives[no] = [](const std::string&) { return false; };
    }
    TakePopup();
    m.flow.Start("gameflow_fsm", "gameflow_fsm_Check_Trial_i000");
    m.Frames();
    return menus;
  }

  static bool AtMainMenu(const Menus& menus) { return menus.flow.document() == "gameflow_fsm" && menus.At(kMainMenu); }

  static bool Healthy(const Menus& menus) {
    if (!menus.flow.error().empty()) std::printf("  menu: %s\n", menus.flow.error().c_str());
    return menus.flow.error().empty();
  }

  // Multiplayer then Online Match from the main menu; true when the Player Match screens are pushed with no popup.
  static bool ReachesOnlineMatch(Menus& menus) {
    const int before = menus.Matches();
    menus.Send("accept_MultiplayerGame");
    menus.flow.Send("accept_PlayerMatch");
    CHECK(Healthy(menus));
    return menus.Matches() == before + 1 && !menus.Popups();
  }

  void LicensedMenus() {
    std::printf("licensed install, stale settings: Multiplayer, cancel, Online Match, Exit Game\n");
    auto menus = MainMenu();
    bool reached = AtMainMenu(*menus);
    for (int visit = 0; visit < 3; ++visit) {
      menus->Send("accept_MultiplayerGame");
      menus->Send("go_back");
      reached = reached && AtMainMenu(*menus);
      const int before = menus->Matches();
      menus->Send("accept_MultiplayerGame");
      menus->flow.Send("accept_PlayerMatch");
      reached = reached && menus->Matches() == before + 1 && !menus->Popups();
      menus->leaving = true;
      menus->Frames();
      reached = reached && AtMainMenu(*menus);
    }
    EXPECT(reached, kOnlineMatchReached);
    menus->Send("accept_ReturnToArcade");
    menus->Send("outro_screen_transition_done");
    const bool asked = menus->At("upsell_fsm_Confirm_Leaving_i000");
    if (asked) menus->Send("accept_No");
    EXPECT(asked && AtMainMenu(*menus) && !Offered(menus->flow), kNoPurchase);
    CHECK(Healthy(*menus));
  }

  // The game's own purchase screen, which only the menus as shipped still have.
  std::unique_ptr<Menus> PurchaseMenus() {
    auto menus = MainMenu(shipped);
    menus->Send("accept_UnlockFullGame");
    menus->Send("outro_screen_transition_done");
    CHECK(menus->At(kPurchaseScreen) && Healthy(*menus));
    return menus;
  }

  // Every way out of a purchase screen works, should a route to it ever be left.
  void ShippedPurchaseScreen(const fs::path& install) {
    std::printf("the shipped menus without a license: the purchase screen with online off, the service away and signed in\n");
    WriteBytes(install / ssf2t::kLicenseRecord, "license_mask=0\n");
    CHECK(!StartsFull(install));
    LoseLicense();
    for (const bool online : {false, true}) {
      SetOnline(online);
      if (online) Cut(*guest);
      for (const char* button : {"BUTTON2", "BUTTON1"}) {
        auto menus = PurchaseMenus();
        menus->Press(button);
        EXPECT(AtMainMenu(*menus) && !menus->Popups(), kBackLeaves);
      }
      auto menus = PurchaseMenus();
      menus->Press("BUTTON4");
      const bool left = menus->flow.Called("BuyFullVersion()") && !menus->Popups() && AtMainMenu(*menus);
      menus->Send("accept_MultiplayerGame");
      menus->Send("go_back");
      EXPECT(left && AtMainMenu(*menus), kPurchaseTrap);
      CHECK(Healthy(*menus));
    }
    Restore(*guest);
    auto menus = PurchaseMenus();
    menus->Press("BUTTON4");
    EXPECT(menus->flow.Called("BuyFullVersion()") && !menus->Popups() && AtMainMenu(*menus), kPurchaseTrap);
    fs::remove(install / ssf2t::kLicenseRecord);
    CHECK(StartsFull(install));
  }

  void RefusedOnlineMatch() {
    std::printf("licensed: Online Match refused with online off, the service away and a network error\n");
    for (int refusal = 0; refusal < 3; ++refusal) {
      SetOnline(refusal != 0);
      if (refusal == 1) Cut(*guest);
      if (refusal == 2) g_net_start_result = 1;
      const std::string title = refusal == 0   ? ssf2t::Tr(ssf2t::kOnlineOffTitle)
                                : refusal == 1 ? ssf2t::Tr(ssf2t::kOnlineUnavailableTitle)
                                               : "";
      auto menus = MainMenu();
      menus->Send("accept_MultiplayerGame");
      bool once = true;
      for (int attempt = 1; attempt <= 2; ++attempt) {
        menus->Send("accept_PlayerMatch");
        once = once && menus->Popup() &&
               (title.empty() || GuestText(build.error_title, ssf2t::kErrorTitleBytes) == title);
        menus->DismissPopup();
        once = once && !menus->Popup() && menus->Popups() == attempt && menus->At(kMultiplayerMenu);
      }
      menus->Send("go_back");
      EXPECT(once && AtMainMenu(*menus) && !Offered(menus->flow), kRefusalOnce);
      CHECK(Healthy(*menus));
      SetOnline(true);
      if (refusal == 1) Restore(*guest);
      g_net_start_result = 0;
      EXPECT(ReachesOnlineMatch(*MainMenu()), kOnlineMatchReached);
    }
  }

  void RefusedInvite() {
    std::printf("licensed: an accepted invite whose sign-in is refused\n");
    for (const bool from_multiplayer : {false, true}) {
      const auto invite = Invited();
      EXPECT(invite.has_value(), "an invite arrives");
      if (!invite) return;
      Press(1);
      const auto ad = guest->service->AcceptInvite(invite->id);
      EXPECT(ad.has_value(), "the invite is accepted");
      if (!ad) return;
      auto menus = MainMenu();
      if (from_multiplayer) menus->Send("accept_MultiplayerGame");
      ssf2t::DeliverAcceptedInvite(*ad, ssf2t::InputSource::kController);
      // What the game's invite handler does with the delivery.
      CHECK(Call(build.invite_info, {1, Alloc(128)}) == 0);
      ssf2t::StoreBE32(base, InviteFlag() + 8, 1);
      ssf2t::StoreBE32(base, InviteFlag(), 1);
      if (from_multiplayer) g_net_start_result = 1;
      else Cut(*guest);
      menus->Frames();
      bool once = menus->Popup() && ssf2t::LoadBE32(base, InviteFlag()) == 0;
      menus->DismissPopup();
      once = once && !menus->Popup() && menus->Popups() == 1 &&
             menus->At(from_multiplayer ? kMultiplayerMenu : kMainMenu);
      if (!from_multiplayer) menus->Send("accept_MultiplayerGame");
      menus->Send("go_back");
      EXPECT(once && AtMainMenu(*menus), kInviteTrap);
      CHECK(Healthy(*menus));

      ssf2t::StoreBE32(base, InviteFlag(), 0);
      ssf2t::StoreBE32(base, build.user_index, 0);
      g_net_start_result = 0;
      if (!from_multiplayer) Restore(*guest);
      peer->service->CancelPlayerMatch();
      CHECK(WaitFor([&] { return peer->snapshot().player_match.session.empty(); }));
      ssf2t::EndMatchInput("test");
      EXPECT(ReachesOnlineMatch(*MainMenu()), kOnlineMatchReached);
    }
  }

  void WalkReport() {
    const fs::path install = work / "licensed" / "plain";
    if (!fs::exists(install)) MakeInstall(install);
    fs::remove(install / ssf2t::kLicenseRecord);
    const fs::path settings = work / "stale.toml";
    WriteBytes(settings, "license_mask = 0\n");
    ClearLicense();
    ssf2t::LoadSettingsFile(settings, rex::SettingLayer::kTitle);
    StartsFull(install);
    SetOnline(true);
    Restore(*guest);
    LicensedMenus();
    if (g_defect != Defect::kNone) return;
    ShippedPurchaseScreen(install);
    RefusedOnlineMatch();
    RefusedInvite();
  }

  // A counterproof first walks the healthy port, then the same walk with its defect.
  void Report() {
    CHECK(documents.count("error_message_fsm") && documents.count("upsell_fsm"));
    CHECK(BecomeFriends(*guest, *peer));
    // A pending invite makes the game's sign-in set the controller mask of the menus' input object.
    if (!ssf2t::LoadBE32(base, build.ui_input_pointer)) ssf2t::StoreBE32(base, build.ui_input_pointer, Alloc(64));
    const Defect defect = std::exchange(g_defect, Defect::kNone);
    WalkReport();
    g_defect = defect;
    if (defect == Defect::kNone || g_failures) return;
    healthy_walk_passed = true;
    WalkReport();
  }

  void Run(PPCContext& context, uint8_t* guest_base) {
    ctx = &context;
    base = guest_base;
    SetOnline(true);
    // The controller that drives the menus, as SetControllerMask leaves it.
    ssf2t::StoreBE32(base, build.user_index, 0);
    if (g_report) return Report();
    if (g_two_friends) return TwoFriends();
    Walk();
  }

  void Walk() {
    LicensesAndInstalls();
    if (g_defect == Defect::kTrialAlwaysFull) return;
    CHECK(BecomeFriends(*guest, *peer));
    if (g_defect != Defect::kNone) {
      Restore(*guest);
      EXPECT(OnlineMatch(), kOnlineMatchReached);
      return;
    }
    SignInGate();
    MenuRoutes();
    Verdicts();
    Input();
    std::printf("create, search, join and leave over a direct path\n");
    CreateAndSearch(online::MatchTransport::kDirect);
    Invites();
    Resume();
    Relay();
    EXPECT(g_refused == 0, "the service refuses no request");
  }
};

Harness* g_harness = nullptr;
bool g_reloaded = false;

REX_FUNC(HarnessEntry) {
  if (g_reloaded) {
    g_harness->ctx = &ctx;
    g_harness->base = base;
    EXPECT(g_harness->GuestFullVersion(), "the title runs again after a shutdown");
    EXPECT(g_marketplace == 0, kNoMarketplace);
  } else {
    g_harness->Run(ctx, base);
  }
  std::fflush(stdout);
}

bool RunGuestThread(rex::kernel::TitleRuntime& runtime, uint32_t entry) {
  auto thread = runtime.GetThreadRegistry().Launch(
      std::make_unique<rex::kernel::KernelThread>(runtime, 1 << 20, 0, entry, 0, 0, true, false));
  if (!thread) return false;
  runtime.GetThreadRegistry().GetObjectWaiter().WaitGuestObject(*thread, 0, 0, 0, nullptr);
  return true;
}

// A shutdown that hangs is a failure, not a wait.
void FailIfStuck(std::chrono::seconds limit) {
  std::thread([limit] {
    std::this_thread::sleep_for(limit);
    std::printf("FAIL the runtime did not shut down\n");
    std::fflush(stdout);
    std::_Exit(3);
  }).detach();
}

int SetupFailed(const char* what) {
  std::printf("setup failed: %s\n", what);
  return 1;
}

rex::Result<void> NotStarted() { return rex::Err(rex::ErrorCategory::kRuntime, "the install was refused"); }

int NotRun(const char* why) {
  std::printf("not run: %s\n", why);
  return 77;
}

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode != "base013" && mode != "tu023") {
    std::printf("usage: %s base013|tu023 [--report=SSF2-28576Y] [--defect=license-from-settings-file|license-lost|trial-always-full]\n",
                argv[0]);
    return 2;
  }
  for (int i = 2; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--report=SSF2-28576Y") g_report = true;
    else if (arg == "--report=SSF2-9VLGXF") g_two_friends = true;
    else if (arg == "--defect=license-from-settings-file") g_defect = Defect::kLicenseFromSettingsFile;
    else if (arg == "--defect=license-lost") g_defect = Defect::kLicenseLost;
    else if (arg == "--defect=trial-always-full") g_defect = Defect::kTrialAlwaysFull;
    else return 2;
  }
  if (g_report ? g_defect == Defect::kTrialAlwaysFull : g_defect == Defect::kLicenseLost) return 2;
  if (g_two_friends && (g_report || g_defect != Defect::kNone)) return 2;
  const char* url = std::getenv("SSF2T_LOBBY_TEST_URL");
  if (!url || !*url) return NotRun("set SSF2T_LOBBY_TEST_URL to a local lobby server");

  const Build build = SelectBuild(mode);
  const fs::path source = SSF2T_SOURCE_DIR;
  if (!fs::exists(source / "game/extracted/default.xex") || !fs::exists(source / "game/extracted/flog_x360.fpg") ||
      (mode == "tu023" && !fs::exists(source / "game/extracted/default.xexp"))) {
    return NotRun("the game files are not on this machine");
  }

  ssf2t::test::HeadlessApp app("ssf2t_online_access_tests");
  if (!app.Start() || !rex::ppc::AddRecompiledCode(REX_RECOMPILED_CODE())) return SetupFailed("runtime modules");
  rex::SettingsRegistry& registry = rex::GetSettingsRegistry();
  ssf2t::RegisterSettingAliases(registry);
  if (!registry.Register(ssf2t::Settings())) return SetupFailed("port settings");

  const fs::path work = rex::platform::GetExecutableFolder() / "online-access-tmp" /
                        (mode + "-" + std::to_string(int(g_defect)) + (g_report ? "-report" : g_two_friends ? "-friends" : ""));
  std::error_code ec;
  fs::remove_all(work, ec);
  fs::create_directories(work, ec);

  int result = 1;
  {
    Harness harness{build, source, work, url};
    harness.ReadFlows();
    const fs::path install = work / fs::path(u8"Jogos \u00C1udio & V\u00EDdeo \u30B2\u30FC\u30E0");
    harness.MakeInstall(install);
    const ssf2t::GameCheck check = ssf2t::CheckGameFiles(install);
    if (check.state != ssf2t::GameFiles::kReady || check.guest != build.guest) {
      std::printf("the install is not this build: %s\n", ssf2t::GameFilesLogText(check).c_str());
      return 1;
    }

    rex::ppc::PPCImage image = ssf2t::GuestImage(build.guest).GetImage();
    static std::vector<PPCFuncMapping> mappings;
    for (const PPCFuncMapping* m = image.func_mappings; m->host; ++m) mappings.push_back(*m);
    const uint32_t entry = uint32_t(image.code_base + image.code_size - 4);
    if (mappings.empty() || mappings.back().address >= entry) return SetupFailed("no free entry address");
    mappings.push_back({entry, HarnessEntry});
    mappings.push_back({0, nullptr});
    image.func_mappings = mappings.data();
    static rex::kernel::RecompiledModule code("ssf2t_hd_remix", image);

    auto runtime = ssf2t::test::MakeTitleRuntime(code);
    if (!runtime || !runtime->GetTitlePaths().game_root.SetText(rex::SettingLayer::kRuntime, ssf2t::Utf8(install))) {
      return SetupFailed("game paths");
    }
    if (auto loaded = harness.StartTitle(install, [&] { return runtime->Load(); }, NotStarted()); !loaded) {
      std::printf("the game did not load from an accented folder\n");
      return 1;
    }
    harness.runtime = runtime.get();

    g_harness = &harness;
    harness.guest = std::make_unique<Player>(url, build.service_guest, 'a', "Guest", "127.0.0.1",
                                             std::initializer_list<uint16_t>{58201, 58203});
    harness.peer = std::make_unique<Player>(url, build.service_guest, 'b', "Friend", "127.0.0.1",
                                            std::initializer_list<uint16_t>{58202, 58204});
    g_service = harness.guest->service.get();
    harness.pump.Add(harness.guest.get());
    harness.pump.Add(harness.peer.get());

    if (!RunGuestThread(*runtime, entry)) return SetupFailed("guest thread");
    const std::set<std::string> walked = g_failed;
    harness.pump.Remove(harness.guest.get());
    harness.pump.Remove(harness.peer.get());
    g_service = nullptr;
    harness.guest.reset();
    harness.peer.reset();

    // Shutdown after online play, a reconnection and the return to the menu; then the same runtime loads again.
    FailIfStuck(std::chrono::seconds(60));
    runtime->Unload(rex::kernel::TitleUnloadReason::kAppStop);
    EXPECT(!runtime->IsLoaded(), "the runtime shuts down after online play");
    g_reloaded = true;
    const bool reloaded = static_cast<bool>(harness.StartTitle(install, [&] { return runtime->Load(); }, NotStarted()));
    EXPECT(reloaded && RunGuestThread(*runtime, entry), "the title loads again after a shutdown");
    runtime.reset();
    std::printf("runtime shut down\n");

    std::printf("%s: %d checks, %d failures\n", mode.c_str(), g_checks, g_failures);
    if (g_report && g_defect != Defect::kNone) {
      // A lost license closes Online Match, but only the 0.4.0 menus turned that into an offer to buy the game.
      std::set<std::string> expected = {kOnlineMatchReached};
      if (g_defect == Defect::kLicenseFromSettingsFile) expected.insert(kNoPurchase);
      const bool detected = harness.healthy_walk_passed && walked == expected;
      std::printf("%s\n", detected ? "exactly the introduced defect is detected"
                                   : "the introduced defect was not detected exactly");
      result = detected ? 0 : 1;
    } else if (g_defect == Defect::kLicenseFromSettingsFile) {
      const bool detected = g_failed.contains(kLicensedRuns) && g_failed.contains(kOnlineMatchReached);
      std::printf("%s\n", detected ? "the 0.4.0 defect is detected" : "the 0.4.0 defect went unnoticed");
      result = detected ? 0 : 1;
    } else if (g_defect == Defect::kTrialAlwaysFull) {
      const bool detected = g_failed.contains(kNotReadyRefused);
      std::printf("%s\n", detected ? "an unlocked trial is detected" : "an unlocked trial went unnoticed");
      result = detected ? 0 : 1;
    } else {
      result = g_checks > 0 && g_failures == 0 ? 0 : 1;
    }
  }
  if (app.Shutdown() != 0) {
    std::printf("FAIL the app did not shut down cleanly\n");
    result = 1;
  }
  std::fflush(stdout);
  return result;
}

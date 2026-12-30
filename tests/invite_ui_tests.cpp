// Bug report SSF2-9VLGXF: the invite prompt, the friend picker and the service's notices over the running game, in a real
// ImGui context and over a real online service whose Worker is scripted. Headless: no window, pad or network.
//
// Run: ssf2t_invite_ui_tests
//      ssf2t_invite_ui_defect_tests --defect=<name>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "online/online_service.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <rex/ui/ui_system.h>

#include "defect_proof.h"
#include "imgui_gamepad.h"
#include "invite_ui.h"
#include "launcher.h"
#include "localization/active_language.h"
#include "localization/ui_text.h"
#include "modal_dialog.h"
#include "native_checks.h"
#include "online/identity.h"
#include "online_notice.h"
#include "online_runtime.h"
#include "player_match_invite.h"

namespace online = ssf2t::online;
using namespace ssf2t::test;
using ssf2t::Tr;

namespace {

constexpr char kPrompts[] = "an invite opens its prompt once, in the player's language";
constexpr char kAccepts[] = "Accept works from the keyboard and the controller, and the game is told which";
constexpr char kDeclines[] = "Decline ends the invite";
constexpr char kLater[] = "Escape and B leave the invite for later and give the game its input back";
constexpr char kEndsAlone[] = "the prompt of an invite that ended closes by itself";
constexpr char kReturns[] = "an invite the service gives back after a reconnection is offered again";
constexpr char kSays[] = "a notice of the service is shown over the game, once, for a few seconds";
constexpr char kFits[] = "every notice and prompt is whole and inside the window, at every size and in both languages";
constexpr char kApart[] = "a notice covers neither the prompt nor its buttons";
constexpr char kTranslated[] = "every text a player may see about an invite is translated";
constexpr char kPicks[] = "the friend picker invites with a key, and B closes it";

constexpr char kToken[] = "4444444444444444444444444444444444444444444444444444444444444444";
constexpr char kFriend[] = "FFFFFFFFFFFFFFFF";
constexpr char kSession[] = "00112233445566aa";

struct Wire {
  std::deque<online::ChannelEvent> in;
  std::vector<std::string> sent;
};

class ScriptedChannel final : public online::LobbyChannel {
 public:
  explicit ScriptedChannel(std::shared_ptr<Wire> wire) : wire_(std::move(wire)) {}
  bool Poll(online::ChannelEvent& out) override {
    if (wire_->in.empty()) return false;
    out = std::move(wire_->in.front());
    wire_->in.pop_front();
    return true;
  }
  void Send(const std::string& text) override { wire_->sent.push_back(text); }
  bool SendBinary(std::vector<uint8_t>&&) override { return true; }
  void Close() override {}

 private:
  std::shared_ptr<Wire> wire_;
};

std::unique_ptr<online::OnlineService> g_service;
std::vector<std::pair<std::string, ssf2t::InputSource>> g_delivered;
std::function<void()> g_open_picker;
bool g_pad_connected = false;

}  // namespace

void SetCursorOverlayOpen(bool) {}

namespace ssf2t {

online::OnlineService& Online() { return *g_service; }
ImFont* LauncherRegularFont() { return ImGui::GetFont(); }
void SetInvitePickerOpener(std::function<void()> open) { g_open_picker = std::move(open); }
void DeliverAcceptedInvite(const online::PlayerMatchAd& ad, InputSource by) { g_delivered.push_back({ad.session, by}); }

// The test presses the pad's keys itself.
ImGuiGamepad::~ImGuiGamepad() = default;
void ImGuiGamepad::Update(ImGuiIO& io) {
  if (g_pad_connected) io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
}
void ImGuiGamepad::Release(ImGuiIO&) {}

}  // namespace ssf2t

namespace {

// The part of the UI system an overlay uses; everything else is out of its reach here.
class FakeUi final : public rex::ui::IUISystem {
 public:
  void PostTask(rex::MoveOnlyFunction<void()> fn) override { tasks_.push_back(std::move(fn)); }
  void AddDialog(std::unique_ptr<rex::ui::IDialog> dialog) override { dialogs_.push_back(std::move(dialog)); }

  void Frame() {
    for (auto& task : std::exchange(tasks_, {})) task();
    ImGuiIO& io = ImGui::GetIO();
    io.DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    for (size_t i = 0; i < dialogs_.size();) {
      if (dialogs_[i]->Draw(io)) {
        ++i;
        continue;
      }
      dialogs_[i]->OnClose();
      dialogs_.erase(dialogs_.begin() + std::ptrdiff_t(i));
    }
    ImGui::Render();
  }

  void Clear() {
    tasks_.clear();
    dialogs_.clear();
  }

  rex::ui::UISettings& GetSettings() override { Unused(); }
  bool IsHeadless() const override { return true; }
  bool HasWindow() const override { return false; }
  bool IsFocused() const override { return true; }
  bool IsMinimized() const override { return false; }
  bool IsFullscreen() const override { return false; }
  rex::f32 GetContentScale() const override { return 1.0f; }
  rex::VideoMode GetVideoMode() const override { Unused(); }
  rex::Result<rex::NativeWindow> GetNativeWindow() const override { Unused(); }
  void RaiseWindow() override { Unused(); }
  void ApplyWindowSize() override { Unused(); }
  bool IsUIThread() const override { return true; }
  bool RunSynchronous(rex::MoveOnlyFunction<void()>) override { Unused(); }
  rex::ScopeGuard AddEventListener(rex::ui::IUIEventListener&) override { Unused(); }
  ImFontAtlas& GetFonts() override { Unused(); }
  ImGuiStyle& GetImGuiStyle() override { Unused(); }
  ImGuiIO& GetImGuiIO() override { Unused(); }
  rex::ui::Style& GetStyle() override { Unused(); }
  rex::Result<void> AddOverlays(std::span<const rex::ui::OverlayConfig>) override { Unused(); }
  void ShowOverlay(std::string_view, bool) override { Unused(); }
  void ToggleOverlay(std::string_view) override { Unused(); }
  rex::Result<rex::ui::IDialog*> GetOverlay(std::string_view) override { Unused(); }
  bool IsAnyOverlayVisible() const override { Unused(); }
  bool IsExclusiveInputActive() const override { Unused(); }
  rex::ScopeGuard AddDialog(rex::ui::IDialog&) override { Unused(); }
  bool HasDialogs() const override { return !dialogs_.empty(); }
  void DrawOverlays(rex::IOverlayRenderer&) override { Unused(); }
  void ShowMessage(rex::MessageType, std::string_view, std::string_view) override { Unused(); }
  rex::Result<rex::u32> ShowChoice(const rex::ui::ChoiceConfig&) override { Unused(); }
  rex::Result<std::vector<std::filesystem::path>> ShowFileDialog(const rex::ui::FileDialogConfig&) override { Unused(); }
  void ShowPrompt(rex::ui::PromptConfig, rex::MoveOnlyFunction<void(rex::ui::PromptResult)>) override { Unused(); }
  void CancelPrompts() override { Unused(); }
  std::vector<rex::ui::Monitor> GetDisplays() override { Unused(); }
  std::vector<rex::platform::HostLocale> GetPreferredLocales() override { Unused(); }

 private:
  [[noreturn]] static void Unused() {
    std::printf("FAIL an overlay of the online service asked the UI system for something new\n");
    std::_Exit(1);
  }

  std::vector<rex::MoveOnlyFunction<void()>> tasks_;
  std::vector<std::unique_ptr<rex::ui::IDialog>> dialogs_;
};

struct ScenarioFailed {};
void Must(bool ok, const char* what, const std::string& where) {
  Expect(ok, what, where);
  if (!ok) throw ScenarioFailed{};
}

struct Size {
  float width, height, scale;
};
constexpr Size kSizes[] = {{1280, 720, 1.0f}, {1920, 1080, 1.5f}, {2880, 1620, 2.25f}, {1920, 1080, 2.25f}, {1280, 720, 1.5f}};
constexpr const char* kLanguages[] = {"en", "pt-BR"};

// The game with its overlays, signed in to a scripted service that recovers matches.
class Game {
 public:
  explicit Game(const char* language = "en", Size size = kSizes[0], std::string name = "RobinB") : friend_name(std::move(name)) {
    ssf2t::localization::SetActiveLanguage(language);
    context_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(size.width, size.height);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    ImGui::GetStyle().FontScaleMain = 1.4f * size.scale;  // the size of the port's own font
    flags_ = io.ConfigFlags;
    g_delivered.clear();
    g_pad_connected = false;

    online::ServiceConfig config;
    config.url = "ws://127.0.0.1:1/";
    config.guest = online::kGuestTu023;
    config.build = kBuild;
    config.version = "0.4.0";
    config.platform = "Windows";
    config.synchronous_probes = true;
    config.identity = [] {
      online::Identity identity;
      identity.token = kToken;
      identity.player_id = online::DerivePlayerId(kToken);
      return identity;
    };
    config.open_channel = [this](const std::string&) {
      wire = std::make_shared<Wire>();
      return std::unique_ptr<online::LobbyChannel>(new ScriptedChannel(wire));
    };
    config.test = [](const online::ConnectionTestRequest&) { return online::ConnectionReport{}; };
    g_service = std::make_unique<online::OnlineService>(std::move(config));
    g_service->Apply({true, "Tester"});
    ssf2t::CreateInviteUi(ui);
    SignIn("\"invites\":[]");
    Frames(2);
    g_service->TakeNotices();
  }
  ~Game() {
    g_service.reset();
    ui.Clear();
    ImGui::DestroyContext(context_);
    ssf2t::localization::SetActiveLanguage("en");
  }

  void SignIn(const std::string& recovery) {
    Tick();
    wire->in.push_back({online::ChannelEvent::Kind::kOpen, ""});
    Tick();
    Reply("hello", "\"player\":\"" + online::DerivePlayerId(kToken) + "\",\"name\":\"Tester\",\"friend_code\":\"4444444444444444\"," +
                       "\"capabilities\":{\"protocol_version\":3,\"match_recovery\":true},\"recovery\":{\"window_ms\":30000," + recovery + "}");
    Reply("friends.list", "\"friends\":[{\"player\":\"" + std::string(kFriend) + "\",\"name\":\"" + friend_name +
                              "\",\"online\":true,\"state\":\"online\",\"platform\":\"Linux\",\"version\":\"0.4.0\",\"guest\":\"tu023\",\"compatible\":true}]");
  }
  void LoseTheService() {
    wire->in.push_back({online::ChannelEvent::Kind::kClosed, "cut"});
    Tick();
    Frames(3);
    now += 2.0;
  }
  // The overlay remembers the invites it has prompted for as long as the program runs.
  std::string Id(int invite) const {
    char text[17];
    std::snprintf(text, sizeof(text), "%08x%08x", unsigned(number_), unsigned(invite));
    return text;
  }
  std::string InviteFields(const std::string& id) const {
    return "{\"id\":\"" + id + "\",\"session\":\"" + kSession + "\",\"player\":\"" + kFriend + "\",\"name\":\"" + friend_name +
           "\",\"guest\":\"tu023\",\"build\":" + std::to_string(kBuild) +
           ",\"slots\":2,\"rules\":{\"rounds\":2},\"platform\":\"Linux\",\"version\":\"0.4.0\",\"left\":60000}";
  }
  void Invite(const std::string& id) { Feed("{\"ev\":\"invite\",\"invite\":" + InviteFields(id) + "}"); }
  void InviteEnds(const std::string& id, const char* reason) {
    Feed("{\"ev\":\"invite.ended\",\"invite\":\"" + id + "\",\"session\":\"" + kSession + "\",\"reason\":\"" + reason + "\"}");
  }
  void Feed(const std::string& text) {
    wire->in.push_back({online::ChannelEvent::Kind::kText, text});
    Tick();
  }
  void Reply(const std::string& op, const std::string& fields) {
    const std::string request = Sent(op);
    const size_t at = request.find("\"seq\":");
    Must(at != std::string::npos, kPrompts, "the client asks for " + op);
    Feed("{\"re\":" + std::to_string(std::atoi(request.c_str() + at + 6)) + ",\"code\":\"ok\"," + fields + "}");
  }
  std::string Sent(const std::string& op) const {
    const auto found = std::find_if(wire->sent.rbegin(), wire->sent.rend(),
                                    [&](const std::string& text) { return text.contains("\"op\":\"" + op + "\""); });
    return found == wire->sent.rend() ? "" : *found;
  }

  void Tick() { g_service->Update(now += 0.01); }
  void Frames(int count) {
    for (int i = 0; i < count; ++i) ui.Frame();
  }
  void Press(ImGuiKey key) {
    ImGui::GetIO().AddKeyEvent(key, true);
    Frames(2);
    ImGui::GetIO().AddKeyEvent(key, false);
    Frames(4);
  }
  const ImGuiWindow* Window(const char* id) const {
    for (const ImGuiWindow* window : context_->Windows) {
      if (window->Active && std::string(window->Name).ends_with(id)) return window;
    }
    return nullptr;
  }
  const ImGuiWindow* Prompt() const { return Window("##invite_prompt"); }
  bool WaitForPrompt() {
    for (int i = 0; i < 60 && !Prompt(); ++i) Frames(1);
    Frames(3);
    return Prompt() != nullptr;
  }
  // Goes to a button as a player does: one key at a time, until the cursor is on it.
  bool Reach(const ImGuiWindow* window, const char* label, ImGuiKey direction, ImGuiKey back) {
    const ImGuiID id = ImGui::GetIDWithSeed(label, nullptr, window->ID);
    for (int i = 0; i < 6; ++i) {
      if (context_->NavId == id && context_->NavCursorVisible) return true;
      Press(i % 2 ? back : direction);
    }
    return context_->NavId == id && context_->NavCursorVisible;
  }
  bool InputIsTheGames() const { return !ssf2t::ModalDialog::AnyOpen() && ImGui::GetIO().ConfigFlags == flags_; }

  // The notice on the screen: what surrounds everything drawn above the windows, and nothing when there is none.
  ImRect Notice() const {
    ImRect all(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (const ImDrawVert& vertex : ImGui::GetForegroundDrawList()->VtxBuffer) all.Add(vertex.pos);
    return all;
  }
  bool Noticed() const { return ImGui::GetForegroundDrawList()->VtxBuffer.Size > 0; }
  // Draws one notice alone: its panel, and the text on it.
  std::pair<ImRect, ImRect> Draw(const std::string& text) {
    ImGui::NewFrame();
    ssf2t::DrawOnlineNotice(text, ImGui::GetIO());
    ImGui::Render();
    ImRect letters(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (const ImDrawVert& vertex : ImGui::GetForegroundDrawList()->VtxBuffer) {
      if (vertex.col == IM_COL32_WHITE) letters.Add(vertex.pos);
    }
    return {Notice(), letters};
  }
  bool Inside(const ImRect& rect) const { return ImRect(ImVec2(0, 0), ImGui::GetIO().DisplaySize).Contains(rect); }

  static constexpr int kBuild = 4;
  FakeUi ui;
  std::shared_ptr<Wire> wire;
  std::string friend_name;
  double now = 100.0;

 private:
  static inline int games_ = 0;

  const int number_ = ++games_;
  ImGuiContext* context_ = nullptr;
  ImGuiConfigFlags flags_ = 0;
};

void OpensOnce() {
  for (const char* language : kLanguages) {
    Game game(language);
    game.Invite(game.Id(1));
    Must(game.WaitForPrompt(), kPrompts, language);
    Must(std::string(game.Prompt()->Name).starts_with(Tr("Online Match invite")), kPrompts, std::string(language) + ", its title");
    Must(ssf2t::ModalDialog::AnyOpen(), kPrompts, "the game's input waits");
    game.Press(ImGuiKey_Escape);
    game.Frames(120);
    Must(!game.Prompt() && g_service->Invites().size() == 1, kPrompts, "once");
  }
}

void Answers() {
  struct Device {
    const char* name;
    ImGuiKey press, next, before;
    ssf2t::InputSource source;
  };
  const Device devices[] = {{"keyboard", ImGuiKey_Enter, ImGuiKey_RightArrow, ImGuiKey_LeftArrow, ssf2t::InputSource::kKeyboard},
                            {"controller", ImGuiKey_GamepadFaceDown, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadDpadLeft, ssf2t::InputSource::kController}};
  for (const char* language : kLanguages) {
    for (const Device& device : devices) {
      const std::string where = std::string(language) + ", " + device.name;
      Game game(language);
      g_pad_connected = device.source == ssf2t::InputSource::kController;
      game.Invite(game.Id(1));
      Must(game.WaitForPrompt() && game.Reach(game.Prompt(), Tr("Decline"), device.next, device.before), kDeclines, where + ", the way there");
      game.Press(device.press);
      game.Frames(60);
      Must(!game.Prompt() && g_service->Invites().empty() && game.Sent("invite.decline").contains(game.Id(1)), kDeclines, where);
      Must(g_delivered.empty() && game.InputIsTheGames(), kDeclines, where + ", nothing else happens");

      game.Invite(game.Id(2));
      Must(game.WaitForPrompt() && game.Reach(game.Prompt(), Tr("Accept"), device.before, device.next), kAccepts, where + ", the way there");
      game.Press(device.press);
      game.Frames(60);
      Must(g_delivered.size() == 1 && g_delivered[0] == std::pair{std::string(kSession), device.source}, kAccepts, where);
      Must(!game.Prompt() && game.Sent("invite.accept").contains(game.Id(2)) && game.InputIsTheGames(), kAccepts, where + ", and the prompt closes");
    }
  }
}

void ForLater() {
  for (const ImGuiKey key : {ImGuiKey_Escape, ImGuiKey_GamepadFaceRight}) {
    Game game;
    g_pad_connected = key == ImGuiKey_GamepadFaceRight;
    game.Invite(game.Id(1));
    Must(game.WaitForPrompt(), kPrompts, "for later");
    ImGui::GetIO().AddKeyEvent(key, true);
    game.Frames(10);
    Must(ssf2t::ModalDialog::AnyOpen(), kLater, "the game does not see the press that closed the prompt");
    ImGui::GetIO().AddKeyEvent(key, false);
    game.Frames(60);
    Must(!game.Prompt() && game.InputIsTheGames(), kLater, "the game's input");
    Must(g_service->Invites().size() == 1 && game.Sent("invite.decline").empty() && game.Sent("invite.accept").empty() && g_delivered.empty(), kLater,
         "the invite");
  }
}

void EndsWhileOpen() {
  for (const char* reason : {"expired", "cancelled", "host_left", "started"}) {
    Game game;
    game.Invite(game.Id(1));
    Must(game.WaitForPrompt(), kPrompts, reason);
    game.InviteEnds(game.Id(1), reason);
    game.Frames(60);
    Must(!game.Prompt() && game.InputIsTheGames() && g_delivered.empty(), kEndsAlone, reason);
    game.Invite(game.Id(2));
    Must(game.WaitForPrompt(), kEndsAlone, std::string(reason) + ", and the next one opens");
  }
}

void ComesBack() {
  Game game;
  game.Invite(game.Id(1));
  Must(game.WaitForPrompt(), kPrompts, "before the connection is lost");
  game.LoseTheService();
  game.Frames(60);
  Must(!game.Prompt() && game.InputIsTheGames(), kReturns, "nothing to accept without a connection");
  game.SignIn("\"invites\":[" + game.InviteFields(game.Id(1)) + "]");
  Must(game.WaitForPrompt() && game.Reach(game.Prompt(), Tr("Accept"), ImGuiKey_LeftArrow, ImGuiKey_RightArrow), kReturns, "it is offered again");
  game.Press(ImGuiKey_Enter);
  game.Frames(60);
  Must(g_delivered.size() == 1 && !game.Prompt(), kReturns, "and can be accepted");
}

void SaysItOnce() {
  Game game;
  game.Frames(int(60 * (ssf2t::kOnlineNoticeSeconds * 4 + 1)));
  Must(!game.Noticed(), kSays, "nothing to say");
  game.Invite(game.Id(1));
  Must(game.WaitForPrompt(), kPrompts, "what it says");
  game.Frames(int(60 * (ssf2t::kOnlineNoticeSeconds + 1)));
  Must(!game.Noticed(), kSays, "the invite itself, for a few seconds");
  for (int i = 0; i < 3; ++i) game.InviteEnds(game.Id(1), "cancelled");
  game.Frames(3);
  Must(game.Noticed(), kSays, "why it ended");
  game.Frames(int(60 * (ssf2t::kOnlineNoticeSeconds + 0.5)));
  Must(!game.Noticed(), kSays, "said three times by the service");
}

// The rules of the queue, without a screen.
void QueueRules() {
  ssf2t::OnlineNotice notice;
  notice.Add({"a", "a", "b"});
  Must(notice.Text(0) == "a" && notice.Text(3.9) == "a" && notice.Text(4.1) == "b", kSays, "one after the other");
  notice.Add({"b"});
  Must(notice.Text(8.2).empty(), kSays, "the same one again");
  notice.Add({"1", "2", "3", "4", "5"});
  Must(notice.Text(9) == "3", kSays, "only the newest wait");
}

// What a player may read about an invite: the pieces around a friend's name.
struct Piece {
  const char *before, *after;
};
constexpr Piece kPieces[] = {
    {"", "'s invite expired."},
    {"", " did not answer your invite in time."},
    {"", " is no longer online. The invite ended."},
    {"", " started a match with another player."},
    {"", " closed the Online Match."},
    {"", " declined your invite."},
    {"The invite expired.", nullptr},
    {"That invite is no longer open.", nullptr},
    {"Your friend is reconnecting. Try again in a moment.", nullptr},
    {"An invite ended while you were reconnecting. Ask your friend for another one.", nullptr},
    {"Your Online Match is open again. Invite your friends again.", nullptr},
};

void Fits() {
  const std::string widest(online::kMaxOnlineNameChars, 'W');
  for (const char* language : kLanguages) {
    for (const Size& size : kSizes) {
      const std::string where = std::string(language) + " at " + std::to_string(int(size.width)) + "x" + std::to_string(int(size.height)) + ", " +
                                std::to_string(int(size.scale * 100)) + "%";
      Game game(language, size, widest);
      game.Invite(game.Id(1));
      Must(game.WaitForPrompt(), kPrompts, where);
      const ImGuiWindow* prompt = game.Prompt();
      Must(game.Inside(prompt->Rect()) && prompt->ScrollMax.x <= 0 && prompt->ScrollMax.y <= 0 &&
               prompt->ContentSize.x <= prompt->WorkRect.GetWidth() + 1 && prompt->ContentSize.y <= prompt->InnerRect.GetHeight() + 1, kFits, where + ", the prompt");
      Must(game.Noticed() && game.Inside(game.Notice()), kFits, where + ", the invite's own notice");
      Must(!game.Notice().Overlaps(prompt->Rect()), kApart, where);
      for (const Piece& piece : kPieces) {
        const std::string text = piece.after ? std::string(*piece.before ? Tr(piece.before) : "") + widest + Tr(piece.after) : Tr(piece.before);
        const auto [panel, letters] = game.Draw(text);
        Must(game.Inside(panel) && panel.Contains(letters) && panel.Min.x >= size.width * 0.5f, kFits, where + ": " + text);
      }
    }
  }
}

void Translated() {
  ssf2t::localization::SetActiveLanguage("pt-BR");
  for (const Piece& piece : kPieces) {
    for (const char* text : {piece.before, piece.after}) {
      if (text && *text) Must(std::string(Tr(text)) != text, kTranslated, text);
    }
  }
  ssf2t::localization::SetActiveLanguage("en");
}

void Picker() {
  Game game;
  g_service->HostPlayerMatch({{"rounds", 2}});
  game.Tick();
  game.Reply("pm.host", "\"session\":\"" + std::string(kSession) + "\"");
  const auto open = [&] {
    g_open_picker();
    game.Frames(5);
    return game.Window("##invite_picker");
  };
  g_pad_connected = true;
  Must(open() != nullptr, kPicks, "opens");
  game.Press(ImGuiKey_GamepadFaceRight);
  game.Frames(60);
  Must(!game.Window("##invite_picker") && game.InputIsTheGames() && game.Sent("invite.send").empty(), kPicks, "B");
  Must(open() != nullptr, kPicks, "opens again");
  game.Press(ImGuiKey_DownArrow);
  game.Press(ImGuiKey_Enter);
  game.Frames(60);
  Must(game.Sent("invite.send").contains(kFriend) && !game.Window("##invite_picker") && game.InputIsTheGames(), kPicks, "Enter");
}

struct Scenario {
  const char* name;
  void (*run)();
};
constexpr Scenario kScenarios[] = {
    {"the prompt opens once", OpensOnce},
    {"accept and decline", Answers},
    {"for later", ForLater},
    {"ends while its prompt is open", EndsWhileOpen},
    {"comes back after a reconnection", ComesBack},
    {"notices", SaysItOnce},
    {"the queue of notices", QueueRules},
    {"every size and language", Fits},
    {"translations", Translated},
    {"the friend picker", Picker},
};

struct Counterproof {
  DefectProof proof;
  void (*scenario)();
};
const Counterproof kCounterproofs[] = {
    {{"prompt_outlives_invite", {kEndsAlone}}, EndsWhileOpen},
    {{"notices_not_shown", {kSays}}, SaysItOnce},
    {{"notice_said_again", {kSays}}, QueueRules},
    {{"notice_text_cut", {kFits}}, Fits},
};

void Run(const Scenario& scenario) {
  const int before = g_failures;
  try {
    scenario.run();
  } catch (const ScenarioFailed&) {
  }
  std::printf("%s %s\n", g_failures == before ? "ok  " : g_defective ? "caught" : "FAIL", scenario.name);
}

}  // namespace

int main(int argc, char** argv) {
  NoCrashDialogs();
  FailIfStuck(std::chrono::seconds(120));
  const std::string asked = argc > 1 ? argv[1] : "";
  if (asked.empty()) {
    for (const Scenario& scenario : kScenarios) Run(scenario);
    std::printf("invites and notices over the game: %d checks, %d failures\n", g_checks, g_failures);
    return g_checks > 0 && g_failures == 0 ? 0 : 1;
  }
#if defined(SSF2T_HAS_DEFECTS)
  for (const Counterproof& known : kCounterproofs) {
    if (asked != "--defect=" + std::string(known.proof.name)) continue;
    return ProveDefect(known.proof, [&] {
      g_defective = !g_defect.empty();
      Run({known.proof.name.data(), known.scenario});
    }, g_failed);
  }
#endif
  return SetupFailed("no such defect in this build");
}

// Menu files that cannot be read safely: the guest buffer they are read in, and the end of the game they cause, in real
// processes with the headless runtime. This program starts itself again as the game, which opens it once more as the
// launcher. No window and no game files.
// Run: ssf2t_unsafe_menus_tests [base013|tu023] [--defect=<name>]

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <sys/prctl.h>
#endif

#include <rex/app/app.h>
#include <rex/cli.h>
#include <rex/gpu/graphics_system.h>
#include <rex/hid/input_system.h>
#include <rex/ui/ui_system.h>

#include "defect_proof.h"
#include "launcher_arguments.h"
#include "localization/active_language.h"
#include "log_filter.h"
#include "log_path.h"
#include "menu_documents.h"
#include "port_settings.h"
#include "process_tree.h"
#include "purchase_menus.h"
#include "session_log.h"
#include "setting_access.h"
#include "title_runtime_support.h"
#include "unsafe_menus_end.h"

namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;
using std::chrono::seconds;
namespace fs = std::filesystem;
using ssf2t::test::ProcessTree;
using ssf2t::test::ReadFacts;
using ssf2t::test::ReadText;
using ssf2t::test::WaitUntil;
using ssf2t::test::WriteText;

constexpr char kReadWithoutOffers[] = "no memory: the game reads the menu without its offers";
constexpr char kGoesOn[] = "no memory: the game goes on";
constexpr char kPosition[] = "no memory: the parser position is in the game's own text";
constexpr char kExactFits[] = "no memory: a text as long as the game's own is read in its place";
constexpr char kTooLongRefused[] = "no memory: a longer text is refused";
constexpr char kStaysInside[] = "no memory: nothing is written past the game's text";
constexpr char kReported[] = "a menu that cannot be made safe is reported once and left as it is";
constexpr char kAsksToEnd[] = "an unsafe menu: the game is asked to end";
constexpr char kExitCode[] = "an unsafe menu: the process ends with code 1";
constexpr char kMessage[] = "an unsafe menu: the player reads why, once, in the program's language";
constexpr char kOneLauncher[] = "an unsafe menu: one launcher opens";
constexpr char kNoLoop[] = "an unsafe menu: the new process shows the launcher, not the game again";
constexpr char kNoOrphan[] = "an unsafe menu: no process is left";
constexpr char kLimited[] = "an unsafe menu: a game that does not stop is ended by the limit";

constexpr char kSafeMenu[] =
    "<FSM name=\"versus_mode_fsm\">\n"
    "<State name=\"menu\"><Transition dst=\"offer\"><signal>accept_Buy</signal></Transition>"
    "<Transition dst=\"menu\"><signal>accept_Stay</signal></Transition></State>\n"
    "<State name=\"offer\"><action>UIScreen_Push(Upsell);</action>"
    "<Transition dst=\"menu\"><signal>go_back</signal></Transition></State>\n"
    "</FSM>\n";
constexpr char kCutShortMenu[] =
    "<FSM name=\"versus_mode_fsm\">\n"
    "<State name=\"menu\"><action>UIScreen_Push(Upsell);</action></State>\n";

constexpr char kEnglish[] =
    "The menu files of the installed game are not the ones this program supports. Click Reinstall Game and select the "
    "game package.";
constexpr char kPortuguese[] =
    "Os arquivos de menu do jogo instalado não são os que este programa aceita. Clique em Reinstalar Jogo e selecione o "
    "pacote do jogo.";

constexpr seconds kHelperLife{60}, kLaunchLimit{20}, kStallLimit{3}, kStayedAfterEnd{6};
constexpr int kStillRunningCode = 7;

std::set<std::string> g_failed;
int g_checks = 0;
int g_reports = 0;
std::string g_read;

void Check(bool passed, const char* what) {
  ++g_checks;
  if (!passed) {
    g_failed.insert(what);
    std::printf("  FAIL %s\n", what);
  }
}

// ---- The guest's memory ------------------------------------------------------------------------------------------

uint32_t NoMemory(uint32_t) { return 0; }

void KeepText(PPCContext& ctx, uint8_t* base) {
  g_read = reinterpret_cast<const char*>(base + ctx.r4.u32);
  ctx.r3.u64 = ctx.r4.u32 + g_read.size();
}

// A text of the guest with guard bytes after it.
struct GuestText {
  static constexpr uint32_t kAt = 16;
  static constexpr size_t kGuard = 64;
  static constexpr uint8_t kGuardByte = 0xCD;

  explicit GuestText(std::string_view text) : size(text.size()), memory(kAt + text.size() + 1 + kGuard, kGuardByte) {
    std::memcpy(memory.data() + kAt, text.data(), size);
    memory[kAt + size] = 0;
  }
  PPCContext Context() const {
    PPCContext ctx{};
    ctx.r4.u64 = kAt;
    return ctx;
  }
  std::string Text() const { return reinterpret_cast<const char*>(memory.data() + kAt); }
  bool GuardIntact() const {
    return std::all_of(memory.begin() + ptrdiff_t(kAt + size + 1), memory.end(),
                       [](uint8_t byte) { return byte == kGuardByte; });
  }

  size_t size;
  std::vector<uint8_t> memory;
};

// As the menu hooks of both builds read a document.
void ReadMenu(GuestText& guest, PPCContext& ctx, const char* image) {
  if (!ssf2t::ParseMenuFlow(ctx, guest.memory.data(), KeepText, image)) KeepText(ctx, guest.memory.data());
}

void TestReadWithoutMemory(const char* image) {
  ssf2t::SetGuestXmlAllocator(NoMemory);
  g_reports = 0;
  ssf2t::SetUnsafeMenuHandler([] { ++g_reports; });
  {
    GuestText guest(kSafeMenu);
    PPCContext ctx = guest.Context();
    ReadMenu(guest, ctx, image);
    std::string again = g_read;
    Check(g_read.find("dst=\"offer\"") == std::string::npos &&
              ssf2t::RemovePurchaseStates(again) == ssf2t::PurchaseRemoval::kNone,
          kReadWithoutOffers);
    Check(g_reports == 0, kGoesOn);
    Check(ctx.r3.u32 == GuestText::kAt + guest.size, kPosition);
    Check(guest.GuardIntact(), kStaysInside);
  }
  for (const size_t longer : {size_t{0}, size_t{1}}) {
    const std::string original(100, 'a'), edited(original.size() + longer, 'b');
    GuestText guest(original);
    PPCContext ctx = guest.Context();
    g_read.clear();
    const bool parsed = ssf2t::ParseGuestXml(ctx, guest.memory.data(), KeepText, edited);
    if (longer == 0) {
      Check(parsed && g_read == edited && ctx.r3.u32 == GuestText::kAt + original.size(), kExactFits);
    } else {
      Check(!parsed && g_read.empty() && guest.Text() == original, kTooLongRefused);
    }
    Check(guest.GuardIntact(), kStaysInside);
  }
  GuestText guest(kCutShortMenu);
  g_reports = 0;
  ssf2t::SetUnsafeMenuHandler([] { ++g_reports; });
  for (int time = 0; time < 2; ++time) {
    PPCContext ctx = guest.Context();
    ReadMenu(guest, ctx, image);
  }
  Check(g_reports == 1 && g_read == kCutShortMenu, kReported);
  ssf2t::SetUnsafeMenuHandler({});
  ssf2t::SetGuestXmlAllocator(nullptr);
}

// ---- The helper processes ----------------------------------------------------------------------------------------

// A helper never outlives its test, even when the test itself is killed.
void LimitHelperLife() {
  std::thread([] {
    std::this_thread::sleep_for(kHelperLife);
    ssf2t::HardExit(99);
  }).detach();
}

bool OpenLog(const fs::path& file) {
  return ssf2t::Settings().detailed_logging.Set(rex::SettingLayer::kRuntime, true).has_value() &&
         ssf2t::AttachSessionLog(file);
}

// The runtime with its UI thread; only a window and the drivers are left out.
class GameApp final : public ssf2t::test::HeadlessApp {
 public:
  explicit GameApp(bool stalls) : HeadlessApp("ssf2t_unsafe_menus_tests"), stalls_(stalls) {}
  rex::ui::IUISystem& ui() { return GetUI(); }

 protected:
  rex::AppSysRequirements GetRequirements() const override {
    rex::AppSysRequirements needs;
    needs.graphics_family = rex::GraphicsFamily::kXenos;
    return needs;
  }
  rex::Result<void> OnConfigure(rex::SettingsRegistry&) override {
    REX_TRY_VOID(GetInput().GetSettings().drivers.SetText(rex::SettingLayer::kTitle, "none"));
    return GetGraphics().GetSettings().driver.SetText(rex::SettingLayer::kTitle, "null");
  }
  void OnShutdown() override {
    if (stalls_) std::this_thread::sleep_for(kHelperLife);
  }

 private:
  bool stalls_;
};

int RunGame(const fs::path& dir, const std::string& image, bool stalls, std::string_view language) {
  if (!OpenLog(ssf2t::NextLogFile(dir, "ssf2t_hd_remix"))) return 4;
  WriteText(dir / (std::to_string(ssf2t::CurrentProcessId()) + ".game"), "1");
  ssf2t::localization::SetActiveLanguage(language);
  GameApp app(stalls);
  if (!app.Start()) return 6;

  bool returning = false;
  std::optional<Clock::time_point> ended;
  std::string shown;
  ssf2t::WatchForUnsafeMenus(
      [&app](auto end) { app.ui().PostTask(std::move(end)); },
      [&] {
        ssf2t::EndForUnsafeMenuFiles(
            [&](std::string_view problem) {
              shown += std::string(problem) + "\n";
              WriteText(dir / "message", shown);
            },
            [&] { ssf2t::OpenLauncherAgain(returning, stalls ? seconds(kStallLimit) : seconds(kHelperLife)); });
        ended = Clock::now();
      });
  ssf2t::SetGuestXmlAllocator(NoMemory);
  // The game's thread reads the menu twice and then never stops by itself.
  std::thread([image] {
    GuestText guest(kCutShortMenu);
    for (int time = 0; time < 2; ++time) {
      PPCContext ctx = guest.Context();
      ReadMenu(guest, ctx, image.c_str());
    }
    std::this_thread::sleep_for(kHelperLife);
  }).detach();

  const auto start = Clock::now();
  while (app.RunFrame()) {
    if (Clock::now() - ended.value_or(Clock::now()) > kStayedAfterEnd || Clock::now() - start > kLaunchLimit) break;
    std::this_thread::sleep_for(milliseconds(5));
  }
  const bool asked = rex::app::IsShutdownRequested();
  WriteText(dir / "facts", asked ? "asked=1\n" : "asked=0\n");
  ssf2t::SetUnsafeMenuHandler({});
  if (!asked) ssf2t::HardExit(kStillRunningCode);
  return app.Shutdown();
}

int RunLauncher(const fs::path& dir, const std::vector<std::string>& arguments) {
  const rex::CLIArgList args = rex::CLIArgList::Parse(arguments);
  const bool shows = ssf2t::ReadLauncherArguments(args.GetOptions(), true).force;
  // Returns once the game's process has ended.
  (void)ssf2t::TakeInheritedSessionLog({dir});
  WriteText(dir / (std::to_string(ssf2t::CurrentProcessId()) + ".launcher"), shows ? "shows=1\n" : "shows=0\n");
  return 0;
}

// ---- The test's side ---------------------------------------------------------------------------------------------

std::vector<fs::path> FilesWith(const fs::path& dir, std::string_view extension) {
  std::vector<fs::path> files;
  for (const auto& entry : fs::directory_iterator(dir)) {
    if (entry.path().extension() == extension) files.push_back(entry.path());
  }
  return files;
}

void TestTheGameEnds(const std::string& image, bool stalls, std::string_view language, const char* message) {
  const std::string name = image + (stalls ? "-stalled-" : "-") + std::string(language);
  std::printf("an unsafe menu ends the game (%s)\n", name.c_str());
  const fs::path dir =
      fs::temp_directory_path() / ("ssf2t_unsafe_menus_" + std::to_string(ssf2t::CurrentProcessId()) + "_" + name);
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir);
  {
    std::vector<std::string> arguments{"--role=game", "--dir=" + dir.string(), "--image=" + image,
                                       "--language=" + std::string(language), "--ssf2t_skip_launcher=true"};
    if (stalls) arguments.push_back("--stalls");
    if (!ssf2t::test::g_defect.empty()) arguments.push_back("--defect=" + std::string(ssf2t::test::g_defect));
    ProcessTree tree(arguments);
    Check(tree.started(), kAsksToEnd);
    WaitUntil([&] { return tree.Ended().has_value(); }, kLaunchLimit + kStayedAfterEnd);
    WaitUntil([&] { return !FilesWith(dir, ".launcher").empty(); }, kLaunchLimit);
    WaitUntil([&] { return tree.Running() == 0; }, seconds(10));

    const auto facts = ReadFacts(dir / "facts");
    Check(facts.contains("asked") && facts.at("asked") == 1, kAsksToEnd);
    Check(tree.Ended() == 1, kExitCode);
    Check(ReadText(dir / "message") == std::string(message) + "\n", kMessage);
    const std::vector<fs::path> launchers = FilesWith(dir, ".launcher");
    Check(launchers.size() == 1, kOneLauncher);
    Check(!launchers.empty() && ReadFacts(launchers.front())["shows"] == 1 && FilesWith(dir, ".game").size() == 1,
          kNoLoop);
    Check(tree.Running() == 0, kNoOrphan);
    std::string log;
    for (const fs::path& file : FilesWith(dir, ".log")) log += ReadText(file);
    Check(!stalls || log.find("did not shut down within") != std::string::npos, kLimited);
  }
  fs::remove_all(dir, ec);
}

void Walk(const std::vector<std::string>& images) {
  g_failed.clear();
  for (const std::string& image : images) {
    TestReadWithoutMemory(image.c_str());
    TestTheGameEnds(image, false, "en", kEnglish);
    TestTheGameEnds(image, false, "pt-BR", kPortuguese);
    TestTheGameEnds(image, true, "en", kEnglish);
  }
}

#if defined(SSF2T_HAS_DEFECTS)
const ssf2t::test::DefectProof kDefects[] = {
    {"no_memory_sells", {kReadWithoutOffers, kGoesOn, kExactFits}},
    {"unsafe_menu_runs", {kAsksToEnd, kExitCode}},
    {"in_place_overflow", {kTooLongRefused, kStaysInside}},
};
#endif

}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::string> arguments(argv + 1, argv + argc);
  std::map<std::string, std::string> options;
  std::vector<std::string> images;
  for (const std::string& argument : arguments) {
    if (argument == "base013" || argument == "tu023") {
      images.push_back(argument);
      continue;
    }
    const size_t equals = argument.find('=');
    options[argument.substr(0, equals)] = equals == std::string::npos ? "" : argument.substr(equals + 1);
  }
  if (options.contains("--role")) {
    LimitHelperLife();
    static std::string defect;
    defect = options["--defect"];
    ssf2t::test::g_defect = defect;
    if (options.contains("--launcher")) return RunLauncher(options["--dir"], arguments);
    return RunGame(options["--dir"], options["--image"], options.contains("--stalls"), options["--language"]);
  }
#if !defined(_WIN32)
  prctl(PR_SET_CHILD_SUBREAPER, 1);
#endif
  if (images.empty()) images = {"base013", "tu023"};
  if (const std::string defect = options["--defect"]; !defect.empty()) {
#if defined(SSF2T_HAS_DEFECTS)
    for (const ssf2t::test::DefectProof& proof : kDefects) {
      if (proof.name == defect) return ssf2t::test::ProveDefect(proof, [&images] { Walk(images); }, g_failed);
    }
#endif
    std::printf("unknown defect %s\n", defect.c_str());
    return 2;
  }
  Walk(images);
  std::printf("%d checks, %zu failures\n", g_checks, g_failed.size());
  return g_failed.empty() ? 0 : 1;
}

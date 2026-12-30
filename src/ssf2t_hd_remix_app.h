#pragma once

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/app/title_app.h>
#include <rex/exit_code.h>
#include <rex/hid/input_system.h>
#include <rex/kernel/module.h>
#include <rex/kernel/object/module_object.h>
#include <rex/kernel/object/object_table.h>
#include <rex/kernel/title_exit.h>
#include <rex/kernel/title_paths.h>
#include <rex/kernel/title_runtime.h>
#include <rex/kernel/types/xex.h>
#include <rex/logging/log_category.h>
#include <rex/logging/logger.h>
#include <rex/path_settings.h>
#include <rex/platform/file.h>
#include <rex/title.h>
#include <rex/ui/style.h>
#include <rex/ui/ui_event.h>
#include <rex/ui/ui_system.h>
#include <rex/version.h>
#include <rex/xam/achievement_manager.h>

#include "achievement_toast.h"
#include "achievement_ui.h"
#include "achievements_overlay.h"
#include "active_log.h"
#include "aspect_ratio.h"
#include "character/character_packages.h"
#include "character/evil_ryu_audio.h"
#include "character/evil_ryu_palette.h"
#include "character/evil_ryu_sprites.h"
#include "character/roster_cells_hook.h"
#include "character/violent_ken_audio.h"
#include "character/ultra_ending.h"
#include "character/violent_ken_data.h"
#include "crash_dump_file.h"
#include "diagnostics.h"
#include "frame_counter.h"
#include "invite_ui.h"
#include "message_box_ui.h"
#include "game_files.h"
#include "game_license.h"
#include "guest_functions.h"
#include "guest_image.h"
#include "infinite_time.h"
#include "infinite_time_ui.h"
#include "online_runtime.h"
#include "ping_display.h"
#include "input_summary.h"
#include "internal_render_scale.h"
#include "launcher.h"
#include "launcher_arguments.h"
#include "launcher_services.h"
#include "launcher_session.h"
#include "local_session.h"
#include "local_session_host.h"
#include "local_session_pads.h"
#include "localization/ui_text.h"
#include "log_filter.h"
#include "log_path.h"
#include "menu_documents.h"
#include "modal_dialog.h"
#include "overlay_rules.h"
#include "platform.h"
#include "relaunch.h"
#include "runtime_identity.h"
#include "session_log.h"
#include "setting_access.h"
#include "settings.h"
#include "slow_step.h"
#include "system_info.h"
#include "trg/game_helpers.h"
#include "unsafe_menus_end.h"
#include "user_data.h"
#include "window_host.h"

namespace ssf2t {

class SuperStreetFighterApp final : public rex::app::TitleApp, private rex::ui::IUIEventListener {
 public:
  // The recompiled image is fixed when the app is built, so it follows the game files found now. Files that are not
  // ready show the launcher, and Play restarts the program if the files it installs call for the other image.
  static int Main(const rex::CLIArgList& args) {
    InitializeProcessUptime();
    SetApplicationId();
    const GuestVersion guest = SelectGuest(CheckGameFiles(GameDataRoot(args))).value_or(GuestVersion::kBase013);
    InstallGuestFunctionTable(GuestImage(guest).GetImage().func_mappings);
    SuperStreetFighterApp app(guest, args);
    if (app.Init(args)) {
      app.RunSession();
    }
    const int code = app.Shutdown();
    app.LogRestartEnd();
    return code;
  }

 protected:
  std::span<const rex::CLIAction> GetActions() const override {
    static constexpr rex::CLIAction kActions[] = {
        {kLauncherArgument, "Shows the launcher even when it is turned off"},
        {kLauncherRendererArgument, "Draws the launcher with auto, software or, on Windows, direct3d11"},
    };
    return kActions;
  }

  // OnConfigure has already read both.
  rex::Result<void> OnAction(const rex::CLIActionHit&) override { return rex::Ok(); }

  void OnRegisterModules(std::vector<rex::IModule*>& modules) override {
    TitleApp::OnRegisterModules(modules);
    modules.push_back(&launcher_services_);
  }

  // Runs before the SDK reads the command line, so the port's files and derived values go in the layers under it.
  rex::Result<void> OnConfigure(rex::SettingsRegistry& registry) override {
    RegisterSettingAliases(registry);
    REX_TRY_VOID(registry.Register(Settings()));
    settings_registered_ = true;

    if (const std::string problem = LocalSessionProblem(); !problem.empty()) {
      failure_shown_ = true;
      rex::ShowMessageBox(rex::MessageType::kError, std::format("{}\n\n{}", kWindowTitle, problem));
      return rex::Err(rex::ErrorCategory::kRuntime, "the test instance cannot be used");
    }

    constexpr rex::SettingLayer kTitle = rex::SettingLayer::kTitle;
    const std::filesystem::path port_folder = PortFolder();
    ChooseUserData(port_folder);
    REX_TRY_VOID(root.SetText(kTitle, Utf8(port_folder)));
    REX_TRY_VOID(REX_PATHS().user_root.SetText(kTitle, Utf8(user_data_.root)));
    REX_TRY_VOID(REX_PATHS().cache_root.SetText(kTitle, Utf8(user_data_.root / "cache")));
    REX_TRY_VOID(REX_PATHS().config_file.SetText(kTitle, ""));
    REX_TRY_VOID(GetTitleRuntime().GetTitlePaths().game_root.SetText(kTitle, Utf8(game_data_root_)));
    REX_TRY_VOID(GetUI().GetSettings().title.SetText(
        kTitle, local_session::Title(kWindowTitle, local_session::Current())));
    // The session log is the port's own file, which can be handed to a restarted process and discarded.
    REX_TRY_VOID(REX_LOGGER().file.SetText(rex::SettingLayer::kRuntime, "false"));
    OpenSessionLog(port_folder);
    REXLOG_INFO("Process {}", CurrentProcessId());
    InstallCrashReports();
    LogUserData();

    shipped_config_ = rex::platform::GetExecutableFolder() / "ssf2t_hd_remix.toml";
    (void)LoadSettingsFile(shipped_config_, kTitle);
    LoadPlayerSettings(PlayerSettingsPath(user_data_.root));
    SelectSavedLanguage();
    if (!TakeLocalSessionProfile()) {
      constexpr char kProfileInUse[] = "Another window already uses this player's profile. Close it and try again.";
      EndWithMessage(kProfileInUse, Tr(kProfileInUse), int(rex::ExitCode::kUsage));
      return rex::Ok();
    }
    ApplyCommandLineSettings(args_);
    SelectSavedLanguage();
    ApplyDetailedLogging();
    InstallSessionLogCleanup();
    RemoveDiscardedSessionLogs();
    TidyCrashDumps(ActiveLogFile().parent_path());
    LogIdentity();
    SetUpCharacterPackages();

    game_settings_.Capture(PlayerSettingsPath(user_data_.root), shipped_config_);
    const LauncherArguments arguments = ReadLauncherArguments(args_.GetOptions(), kWindowsBuild);
    if (!arguments.error.empty()) {
      EndWithMessage(arguments.error, WithValue(Tr(arguments.error_text), arguments.error_value),
                     int(rex::ExitCode::kUsage));
      return rex::Ok();
    }
    show_launcher_ = ShouldShowLauncher(game_data_root_) || arguments.force;
    if (show_launcher_) {
      ShowLauncher(arguments.renderer);
      if (launcher_.choice() != LauncherChoice::kPlay) {
        LogLauncherEnd();
        rex::app::RequestShutdown(launcher_failed_ ? 1 : 0);
        return rex::Ok();
      }
      game_settings_.Apply();
      ApplyDetailedLogging();
    } else {
      ApplyStartupSettings();
    }
    ApplyWindow(rex::SettingLayer::kFile, MonitorForSetting(Settings().monitor.Get()).scale);
    local_session::ApplySettings();
    return rex::Ok();
  }

  rex::Result<void> OnInit() override {
    rex::ui::IUISystem& ui = GetUI();
    if (!ui.HasWindow()) {
      ReportGameGraphicsFailure("The game window could not be opened.");
      return rex::Err(rex::ErrorCategory::kRuntime, "no window");
    }
#if !defined(_WIN32)
    // SDL lists the displays only once it has started, which on Linux is after OnConfigure.
    ApplyWindow(rex::SettingLayer::kRuntime, WindowContentScale(ui));
    local_session::StartWindowed();
#endif
    if (!show_launcher_ && ShiftHeldAfterWindowOpened() && ReturnToLauncher()) {
      rex::app::RequestShutdown(0);
      return rex::Ok();
    }
    LoadLauncherFonts(&ui.GetFonts(), WindowContentScale(ui));
    ui.PostTask([&ui] { ApplyAchievementsStyle(ui.GetStyle().achievements); });
    ApplyWindowIcon();
    listener_guard_ = ui.AddEventListener(*this);
    return rex::Ok();
  }

  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime& title) override {
    RequireSelectedImage(title);
    LogSession();
    rex::ui::IUISystem& ui = GetUI();
    AttachWindowHost(ui, GetInput(),
                     {{ImGuiKey_F2, ToggleFrameCounter},
                      {ImGuiKey_F3, TogglePingDisplay},
                      {ImGuiKey_F7, [this] { ToggleAchievements(); }},
                      {ImGuiKey_F10, [this] { ToggleInfiniteTimeFromKey(); }}});
    CheckWindowDisplay(WindowNativeHandle(ui), Settings().monitor.Get());
    local_session::PlaceGameWindow(ui);
    CreateFrameCounter(ui);
    CreatePingDisplay(ui);
    CreateInviteUi(ui);
    CreateMessageBoxUi(ui);
    CreateInfiniteTimeNotice(ui);
    SetInfiniteTimeXexSupported(InfiniteTimeXexSupported(game_data_root_));
    QueueStartupInfiniteTimeNotice(
        InfiniteTimeActive(Settings().infinite_time.Get(), Settings().online_enabled.Get()));
    toast_ = std::make_unique<AchievementToast>(ui, title);
    toast_guard_ = ui.AddDialog(*toast_);
    unlock_guard_ = title.GetAchievementManager().RegisterNotificationCallback(
        [toast = toast_.get()](const rex::xam::AchievementEvent& event) { toast->Push(event.achievement); });
    SetAchievementsOpener([this] { GetUI().PostTask([this] { OpenAchievements(); }); });
    WatchForUnsafeMenus([this](auto end) { GetUI().PostTask(std::move(end)); }, [this] { EndForUnsafeMenus(); });
    return rex::Ok();
  }

  // The program ends with the game, as a console returns to the dashboard; the SDK would ask first.
  void OnTitleExit(rex::kernel::TitleExitReason reason) override {
    const bool failed = reason == rex::kernel::TitleExitReason::kTitleDataError ||
                        reason == rex::kernel::TitleExitReason::kBugCheck;
    rex::app::RequestShutdown(failed ? 1 : 0);
  }

  void OnTitleUnload(rex::kernel::TitleRuntime&) override { CloseTitleUi(); }

  void OnShutdown() override {
    CloseTitleUi();
    listener_guard_ = {};
    DetachWindowHost();
    local_session::ReleaseController();
    REXLOG_INFO("{}", FormatCleanExit(ProcessUptimeText()));
  }

  void OnRelease() override {
    FinalizeSessionLog();
    if (settings_registered_) {
      REX_SETTINGS().Unregister(Settings());
      settings_registered_ = false;
    }
    TitleApp::OnRelease();
  }

  // A graphics driver that cannot start fails while the providers come up, before OnInit.
  void ReportError(std::string_view message) override {
    if (failure_shown_) {
      return;
    }
    if (GetPhase() == rex::app::AppPhase::kProviders) {
      ReportGameGraphicsFailure(message);
      return;
    }
    TitleApp::ReportError(message);
  }

  // The port writes crashes to the session log and shows no dialog.
  rex::platform::CrashReporterOptions GetCrashOptions() override { return {.show_dialog = false}; }

 private:
  SuperStreetFighterApp(GuestVersion guest, const rex::CLIArgList& args)
      : TitleApp("ssf2t_hd_remix", GuestImage(guest)),
        guest_(guest),
        args_(args),
        game_data_root_(GameDataRoot(args)) {}

  void RunSession() {
    if (returning_) {
      return;
    }
    if (show_launcher_) {
      if (launcher_.choice() != LauncherChoice::kPlay) {
        return;
      }
    } else {
      ConfigureOnline(user_data_.root, guest_);
    }
    const bool started = [this] {
      const SlowStep step("loading the game");
      return static_cast<bool>(StartTitle(game_data_root_, [this] { return LaunchTitle(); },
                                          [this](const GameCheck& check) { return RefuseStart(check); }));
    }();
    if (started) {
      Run();
    } else {
      ReturnToLauncher();
    }
  }

  void OnInputEvent(rex::InputEvent&) override {}

  void OnUIEvent(const rex::ui::UIEvent& event) override {
    if (event.GetType() == rex::ui::UIEvent::Type::kDPIChanged) {
      UpdateLauncherFonts(WindowContentScale(GetUI()));
    } else if (event.GetType() == rex::ui::UIEvent::Type::kClose) {
      OnWindowClose();
    }
  }

  // Window close ends the process without teardown: the guest main thread may be inside D3D code that never waits.
  static void OnWindowClose() {
    REXLOG_INFO("Window closing, hard-exiting process.");
    DiscardSessionLogBeforeHardExit();
    HardExit(0);
  }

  static constexpr std::chrono::seconds kRestartShutdownLimit{5};
#if defined(_WIN32)
  static constexpr bool kWindowsBuild = true;
#else
  static constexpr bool kWindowsBuild = false;
#endif

  bool RestartForGame() {
    restart_requested_ = std::chrono::steady_clock::now();
    REXLOG_INFO("Restart: starting the game in a new process, {} replaces {}",
                GuestExecutableVersion(CheckGameFiles(game_data_root_).guest), GuestExecutableVersion(guest_));
    std::optional<ProcessId> game;
    if (!local_session::HandOver(local_session::Current(), [&game] {
          game = RelaunchSelf(L"--ssf2t_skip_launcher=true");
          return game.has_value();
        })) {
      REXLOG_ERROR("Restart: the game process was not started, the launcher stays open");
      return false;
    }
    REXLOG_INFO("Restart: process {} started in {} ms", *game, MillisecondsSinceRestart());
    LimitShutdown(kRestartShutdownLimit);
    return true;
  }

  // The game did not start and the player has read why. A new process shows the launcher, to change a setting or quit.
  bool ReturnToLauncher() {
    return local_session::HandOver(local_session::Current(),
                                   [this] { return OpenLauncherAgain(returning_, kRestartShutdownLimit); });
  }

  void ReportGameGraphicsFailure(std::string_view message) {
    failure_shown_ = true;
    REXLOG_ERROR("The game's graphics could not start: {}", message);
#if defined(_WIN32)
    rex::ShowMessageBox(rex::MessageType::kError,
                        std::format("{}\n\n{}\n{}\n\n{}", kWindowTitle, Tr("The game's graphics could not start."),
                                    Tr(std::string(message)),
                                    Tr("The launcher opens again, where another graphics card can be selected.")));
#else
    ReportGraphicsFailure();
#endif
    ReturnToLauncher();
  }

  // Play is offered only for files that are ready, so these changed since or lost their license. The launcher fixes both.
  rex::Result<void> RefuseStart(const GameCheck& check) {
    REXLOG_ERROR("Startup: the game was not started. {}", GameFilesLogText(check));
    const std::string problem =
        check.state == GameFiles::kReady
            ? std::string(Tr("The license of the installed game could not be applied. Restart the program and try again."))
            : DescribeGameFilesProblem(check);
    rex::ShowMessageBox(rex::MessageType::kError, std::format("{}\n\n{}", kWindowTitle, problem));
    return rex::Err(rex::ErrorCategory::kRuntime, "the game files are not ready");
  }

  void EndForUnsafeMenus() {
    failure_shown_ = true;
    EndForUnsafeMenuFiles(
        [](std::string_view problem) {
          rex::ShowMessageBox(rex::MessageType::kError, std::format("{}\n\n{}", kWindowTitle, problem));
        },
        [this] { ReturnToLauncher(); });
  }

  void EndWithMessage(std::string_view logged, std::string_view shown, int exit_code) {
    REXLOG_ERROR("{}", logged);
    rex::ShowMessageBox(rex::MessageType::kError, std::format("{}\n\n{}", kWindowTitle, shown));
    show_launcher_ = true;
    rex::app::RequestShutdown(exit_code);
  }

  // The runtime skips OnShutdown when it is ended before the game's window exists.
  void LogLauncherEnd() const {
    if (launcher_.choice() != LauncherChoice::kRestart) {
      REXLOG_INFO("{}", FormatCleanExit(ProcessUptimeText()));
    }
  }

  void LogRestartEnd() const {
    if (launcher_.choice() == LauncherChoice::kRestart) {
      REXLOG_INFO("Restart: launcher window destroyed, process {} ends {} ms after the request", CurrentProcessId(),
                  MillisecondsSinceRestart());
    }
  }

  long long MillisecondsSinceRestart() const {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - restart_requested_)
        .count();
  }

  // Before the game's window, renderer and audio exist: the launcher has a window and a renderer of its own, and both
  // are gone when this returns.
  void ShowLauncher(const std::string& renderer) {
    REXLOG_INFO("Launcher shown");
    LauncherCallbacks callbacks;
    callbacks.play = [this] { launcher_.Play(); };
    callbacks.guest_changed = [this] { return NeedsOtherGuest(CheckGameFiles(game_data_root_), guest_); };
    callbacks.restart = [this] { return launcher_.Restart([this] { return RestartForGame(); }); };
    callbacks.quit = [this] { launcher_.Quit(); };
    callbacks.stopping = [] { return rex::app::IsShutdownRequested(); };
    const std::filesystem::path port_folder = PortFolder();
    const std::filesystem::path logs = LogsFolder(port_folder, user_data_.root, ActiveLogFile(), IsAppImage(port_folder));
    const LauncherPaths paths{game_data_root_,    user_data_.root,           PlayerSettingsPath(user_data_.root), logs,
                              user_data_.outcome, launcher_services_.files()};
    if (const auto failure = RunLauncher(paths, game_settings_, std::move(callbacks), renderer)) {
      launcher_failed_ = true;
      REXLOG_ERROR("{}", *failure);
      // The first line is this port's text; the rest comes from the system.
      const size_t end = std::min(failure->find('\n'), failure->size());
      rex::ShowMessageBox(rex::MessageType::kError,
                          std::format("{}\n\n{}{}", kWindowTitle, Tr(failure->substr(0, end)), failure->substr(end)));
    }
  }

  // The recompiled code belongs to one executable version; any other image in guest memory must not run.
  void RequireSelectedImage(rex::kernel::TitleRuntime& title) const {
    const std::string loaded = LoadedExecutableVersion(title);
    if (LoadedVersionMatches(guest_, loaded)) {
      REXLOG_INFO("Game executable: version {}", loaded);
      return;
    }
    const std::string message = DescribeLoadedVersionMismatch(guest_, loaded);
    REXLOG_ERROR("{}", message);
    rex::ShowMessageBox(rex::MessageType::kError, message);
    HardExit(1);
  }

  static std::string LoadedExecutableVersion(rex::kernel::TitleRuntime& title) {
    const auto module =
        title.GetObjectTable().Get<rex::kernel::ModuleObject>(title.GetModuleRegistry().GetExecutable().value_or(0));
    rex::kernel::XEXOptExecutionInfo* info = nullptr;
    if (!module || rex::kernel::XFAILED(module->GetOptHeader(rex::kernel::kXEXHeaderExecutionInfo,
                                                                      reinterpret_cast<void**>(&info))) ||
        info == nullptr) {
      return {};
    }
    return FormatXexVersion(info->version_value);
  }

  void LogSession() {
    rex::ui::IUISystem& ui = GetUI();
    const int monitor = game_settings_.GetInt("monitor", Settings().monitor.Get());
    StartupWindowInfo window;
    window.fullscreen = ui.IsFullscreen();
    window.selected_width = game_settings_.GetInt("window_width", Settings().window_width.Get());
    window.selected_height = game_settings_.GetInt("window_height", Settings().window_height.Get());
    window.configured_width = Settings().window_width.Get();
    window.configured_height = Settings().window_height.Get();
    const DrawableSize drawable = CurrentDrawableSize(ui);
    window.output_width = drawable.width;
    window.output_height = drawable.height;
    window.controller = ControllerSummary();
    LogStartupDiagnostics(game_settings_, MonitorForSetting(monitor), monitor, game_data_root_, window);
    REXLOG_INFO("{}", DescribeInternalRenderResolution(
                          std::max(1, int(Settings().resolution_scale.Get())), Settings().internal_render_scale.Get(),
                          GuestWidth(ParseAspectRatio(Settings().aspect_ratio.Get()))));
#if defined(_WIN32)
    REXLOG_INFO("Scheduling: {}", trg::TuneProcessScheduling());
#endif
  }

  void ToggleInfiniteTimeFromKey() {
    if (!InfiniteTimeToggleAllowed(Settings().online_enabled.Get())) {
      ShowInfiniteTimeMessage(kInfiniteTimeOnlineNotice, kInfiniteTimeToggleNoticeSeconds);
      return;
    }
    ShowInfiniteTimeNotice(ToggleInfiniteTime(game_settings_), kInfiniteTimeToggleNoticeSeconds);
  }

  void ToggleAchievements() {
    switch (ToggleOverlay(achievements_ != nullptr, ModalDialog::AnyOpen())) {
      case OverlayToggle::kClose:
        achievements_->RequestClose();
        break;
      case OverlayToggle::kOpen:
        GetUI().PostTask([this] { OpenAchievements(); });
        break;
      case OverlayToggle::kNone:
        break;
    }
  }

  void OpenAchievements() {
    if (achievements_ || ModalDialog::AnyOpen() || !GetTitleRuntime().IsLoaded()) {
      return;
    }
    achievements_ =
        std::make_unique<AchievementsOverlay>(GetUI(), GetTitleRuntime(), [this] { CloseAchievementsSoon(); });
    achievements_guard_ = GetUI().AddDialog(*achievements_);
  }

  // The overlay calls this from its own last frame, so it is destroyed after that frame.
  void CloseAchievementsSoon() {
    GetUI().PostTask([this] { CloseAchievements(); });
  }

  void CloseAchievements() {
    achievements_guard_ = {};
    achievements_.reset();
  }

  void CloseTitleUi() {
    SetAchievementsOpener({});
    SetUnsafeMenuHandler({});
    unlock_guard_ = {};
    toast_guard_ = {};
    toast_.reset();
    CloseAchievements();
  }

  std::string LocalSessionProblem() const {
    const local_session::Session* session = local_session::Current();
    if (session) {
      const auto profile = PathArgument(args_, "user_data_root", "app.user_root");
      if (!profile || !local_session::IsOwnProfile(*session, *profile)) {
        return "A test instance needs the --user_data_root of its player. Start it with tools/online-instances.";
      }
    }
    return local_session::FromEnvironment().problem;
  }

  bool TakeLocalSessionProfile() const {
    if (!local_session::Current()) {
      return true;
    }
    if (!ClaimOnlineProfile(user_data_.root)) {
      return false;
    }
    if (!local_session::WriteProcessRecord(user_data_.root)) {
      REXLOG_WARN("Test instance: the profile's process record could not be written");
    }
    local_session::ClaimController();
    return true;
  }

  void OpenSessionLog(const std::filesystem::path& port_folder) {
    std::filesystem::path file;
    const local_session::Session* session = local_session::Current();
    const std::filesystem::path own_logs = session ? session->logs : user_data_.root / "logs";
    if (const auto inherited = TakeInheritedSessionLog({port_folder / "logs", user_data_.root / "logs", own_logs})) {
      file = *inherited;
    } else if (const auto chosen = args_.Get("log_file"); chosen && !chosen->empty()) {
      file = PathFromUtf8(std::string(*chosen));
    } else if (session) {
      file = NextLogFile(session->logs, "ssf2t_hd_remix");
    } else {
      file = NextLogFile(LogsFolder(port_folder, user_data_.root, {}, IsAppImage(port_folder)), "ssf2t_hd_remix");
    }
    if (file.empty() || !AttachSessionLog(file)) {
      REXLOG_WARN("The session log could not be opened");
    }
  }

  void LogUserData() const {
    const UserDataMessage message = DescribeUserData(user_data_);
    if (message.warning) {
      REXLOG_WARN("{}", message.text);
    } else {
      REXLOG_INFO("{}", message.text);
    }
  }

  void LogIdentity() const {
    const SlowStep step("checking the game files");
    const ApplicationIdentity identity{
        .product = "Super Street Fighter II Turbo HD Remix",
        .version = SSF2T_PORT_VERSION,
        .build_config = BuildConfigurationName(),
        .architecture = ArchitectureName(),
        .sdk = REXGLUE_VERSION_STRING,
        .backend = GraphicsBackendName(),
    };
    REXLOG_INFO("{}", FormatApplicationVersion(identity));
    REXLOG_INFO("{}", FormatBuildIdentity(identity));
    RuntimeIdentity runtime = ConfiguredRuntimeIdentity();
    runtime.stamp = rex::GetBuildStamp();
    REXLOG_INFO("{}", FormatRuntimeIdentity(runtime, identity));
    REXLOG_INFO("{}", GameFilesLogText(CheckGameFiles(game_data_root_)));
  }

  // Before the launcher: its Online page and the online service ask which fighters this install can offer.
  void SetUpCharacterPackages() {
    const SlowStep step("checking the character packages");
    const std::filesystem::path packages = character::CharacterPackageFolder(rex::platform::GetExecutableFolder());
    character::SetEvilRyuPaletteDirectory(packages);
    character::SetEvilSpriteDirectory(packages);
    character::SetEvilAudioDirectory(packages);
    character::SetViolentKenDirectory(packages);
    character::SetUltraEndingDirectory(packages);
    character::SetRosterCellDirectories(packages, game_data_root_);
    character::SetViolentKenAudioDirectory(packages);
    const character::CharacterPackageReport report = character::ValidateCharacterPackages(packages);
    for (size_t index = 0; index < report.statuses.size(); ++index) {
      if (report.statuses[index] == character::PackageStatus::kValid) continue;
      REXLOG_WARN("Character package {}: {}", character::kCharacterPackages[index].file,
                  character::PackageStatusName(report.statuses[index]));
    }
    REXLOG_INFO("Character packages: {} of {} valid, Evil Ryu {}, Violent Ken {}", report.valid, report.statuses.size(),
                report.evil_ryu ? "ready" : "disabled", report.violent_ken ? "ready" : "disabled");
  }

  static std::optional<std::filesystem::path> PathArgument(const rex::CLIArgList& args, std::string_view flat,
                                                           std::string_view name) {
    for (const std::string_view key : {flat, name}) {
      if (const auto value = args.Get(key); value && !value->empty()) {
        return PathFromUtf8(std::string(*value));
      }
    }
    return std::nullopt;
  }

  static std::filesystem::path GameDataRoot(const rex::CLIArgList& args) {
    return PathArgument(args, "game_data_root", "title.game_root").value_or(PortFolder() / "game");
  }

  static bool IsAppImage(const std::filesystem::path& port_folder) {
    return port_folder != rex::platform::GetExecutableFolder();
  }

  void ChooseUserData(const std::filesystem::path& port_folder) {
    const auto chosen = PathArgument(args_, "user_data_root", "app.user_root");
    user_data_ = SelectUserData(
        {port_folder, chosen.value_or(rex::platform::GetUserFolder() / "ssf2t_hd_remix"), chosen.has_value()});
  }

  const GuestVersion guest_;
  const rex::CLIArgList args_;
  const std::filesystem::path game_data_root_;
  std::filesystem::path shipped_config_;
  GameSettings game_settings_;
  UserDataSelection user_data_;
  LauncherServices launcher_services_;
  LauncherSession launcher_;
  std::chrono::steady_clock::time_point restart_requested_;
  std::unique_ptr<AchievementToast> toast_;
  std::unique_ptr<AchievementsOverlay> achievements_;
  rex::ScopeGuard listener_guard_;
  rex::ScopeGuard toast_guard_;
  rex::ScopeGuard unlock_guard_;
  rex::ScopeGuard achievements_guard_;
  bool show_launcher_ = false;
  bool settings_registered_ = false;
  bool failure_shown_ = false;
  bool launcher_failed_ = false;
  bool returning_ = false;
};

}  // namespace ssf2t

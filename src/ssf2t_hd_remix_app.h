#pragma once

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <rex/app/title_app.h>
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
#include "launcher_session.h"
#include "log_filter.h"
#include "log_path.h"
#include "modal_dialog.h"
#include "overlay_rules.h"
#include "platform.h"
#include "relaunch.h"
#include "session_log.h"
#include "setting_access.h"
#include "settings.h"
#include "slow_step.h"
#include "system_info.h"
#include "trg/game_helpers.h"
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
  // Runs before the SDK reads the command line, so the port's files and derived values go in the layers under it.
  rex::Result<void> OnConfigure(rex::SettingsRegistry& registry) override {
    RegisterSettingAliases(registry);
    REX_TRY_VOID(registry.Register(Settings()));
    settings_registered_ = true;

    constexpr rex::SettingLayer kTitle = rex::SettingLayer::kTitle;
    const std::filesystem::path port_folder = PortFolder();
    ChooseUserData(port_folder);
    REX_TRY_VOID(root.SetText(kTitle, Utf8(port_folder)));
    REX_TRY_VOID(REX_PATHS().user_root.SetText(kTitle, Utf8(user_data_.root)));
    REX_TRY_VOID(REX_PATHS().cache_root.SetText(kTitle, Utf8(user_data_.root / "cache")));
    REX_TRY_VOID(REX_PATHS().config_file.SetText(kTitle, ""));
    REX_TRY_VOID(GetTitleRuntime().GetTitlePaths().game_root.SetText(kTitle, Utf8(game_data_root_)));
    REX_TRY_VOID(GetUI().GetSettings().title.SetText(kTitle, kWindowTitle));
    // The session log is the port's own file, which can be handed to a restarted process and discarded.
    REX_TRY_VOID(REX_LOGGER().file.SetText(rex::SettingLayer::kRuntime, "false"));
    OpenSessionLog(port_folder);
    REXLOG_INFO("Process {}", CurrentProcessId());
    InstallCrashReports();
    LogUserData();

    shipped_config_ = rex::platform::GetExecutableFolder() / "ssf2t_hd_remix.toml";
    (void)LoadSettingsFile(shipped_config_, kTitle);
    LoadPlayerSettings(PlayerSettingsPath(user_data_.root));
    ApplyCommandLineSettings(args_);
    ApplyDetailedLogging();
    InstallSessionLogCleanup();
    RemoveDiscardedSessionLogs();
    LogIdentity();
    SetUpCharacterPackages();
    ApplyStartupSettings();

    game_settings_.Capture(PlayerSettingsPath(user_data_.root), shipped_config_);
    show_launcher_ = ShouldShowLauncher(game_data_root_);
    if (show_launcher_) {
      PrepareLauncherWindow();
    }
    ApplyWindow(rex::SettingLayer::kFile, MonitorForSetting(Settings().monitor.Get()).scale);
    return rex::Ok();
  }

  rex::Result<void> OnInit() override {
    rex::ui::IUISystem& ui = GetUI();
    if (!ui.HasWindow()) {
      ShowGraphicsFailure();
      return rex::Err(rex::ErrorCategory::kRuntime, "no window");
    }
#if !defined(_WIN32)
    // SDL lists the displays only once it has started, which on Linux is after OnConfigure.
    if (show_launcher_) {
      PrepareLauncherWindow();
    }
    ApplyWindow(rex::SettingLayer::kRuntime, WindowContentScale(ui));
#endif
    game_settings_.CaptureLateRegistered();
    game_settings_.MarkWindowCreated();
    game_settings_.MarkRuntimeBuilt();
    if (!show_launcher_ && ShiftHeldAfterWindowOpened()) {
      show_launcher_ = true;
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
    if (launcher_.choice() == LauncherChoice::kRestart) {
      REXLOG_INFO("Restart: closing the launcher window");
    } else {
      REXLOG_INFO("{}", FormatCleanExit(ProcessUptimeText()));
    }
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
      REXLOG_ERROR("{}", message);
      ShowGraphicsFailure();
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
    if (show_launcher_) {
      OpenLauncher();
      while (launcher_.open() && RunFrame()) {
      }
      if (launcher_.choice() != LauncherChoice::kPlay) {
        return;
      }
      game_settings_.Apply();
      ApplyDetailedLogging();
    } else {
      ConfigureOnline(user_data_.root, guest_);
    }
    const bool started = [this] {
      const SlowStep step("loading the game");
      return static_cast<bool>(StartTitle(game_data_root_, [this] { return LaunchTitle(); }));
    }();
    if (started) {
      Run();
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

  bool RestartForGame() {
    restart_requested_ = std::chrono::steady_clock::now();
    REXLOG_INFO("Restart: starting the game in a new process");
    const std::optional<ProcessId> game = RelaunchSelf(L"--ssf2t_skip_launcher=true");
    if (!game) {
      REXLOG_ERROR("Restart: the game process was not started, the launcher stays open");
      return false;
    }
    REXLOG_INFO("Restart: process {} started in {} ms", *game, MillisecondsSinceRestart());
    LimitShutdown(kRestartShutdownLimit);
    return true;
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

  void OpenLauncher() {
    REXLOG_INFO("Launcher shown");
    LauncherCallbacks callbacks;
    callbacks.play = [this] { launcher_.Play(); };
    callbacks.window_changed = [this] { return game_settings_.WindowChanged() || game_settings_.RuntimeChanged(); };
    callbacks.guest_changed = [this] { return NeedsOtherGuest(CheckGameFiles(game_data_root_), guest_); };
    callbacks.restart = [this] { return launcher_.Restart([this] { return RestartForGame(); }); };
    callbacks.quit = [this] { launcher_.Quit(); };
    callbacks.window_handle = [this] { return WindowNativeHandle(GetUI()); };
    callbacks.window_fullscreen = [this] { return GetUI().IsFullscreen(); };
    callbacks.set_window_fullscreen = [this](bool fullscreen) {
      (void)GetUI().GetSettings().fullscreen.Set(rex::SettingLayer::kRuntime, fullscreen);
    };
    const std::filesystem::path port_folder = PortFolder();
    const std::filesystem::path logs = LogsFolder(port_folder, user_data_.root, ActiveLogFile(), IsAppImage(port_folder));
    GetUI().AddDialog(CreateLauncher({game_data_root_, user_data_.root, PlayerSettingsPath(user_data_.root), logs,
                                      user_data_.outcome},
                                     game_settings_, std::move(callbacks)));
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
    unlock_guard_ = {};
    toast_guard_ = {};
    toast_.reset();
    CloseAchievements();
  }

  void ShowGraphicsFailure() {
    failure_shown_ = true;
    REXLOG_WARN("Graphics unavailable; opening the launcher without graphics");
    RunLauncherWithoutGraphics(DescribeGameFiles());
  }

  void OpenSessionLog(const std::filesystem::path& port_folder) {
    std::filesystem::path file;
    if (const auto inherited = TakeInheritedSessionLog({port_folder / "logs", user_data_.root / "logs"})) {
      file = *inherited;
    } else if (const auto chosen = args_.Get("log_file"); chosen && !chosen->empty()) {
      file = PathFromUtf8(std::string(*chosen));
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

  GraphicsFallbackInfo DescribeGameFiles() const {
    switch (CheckGameFiles(game_data_root_).state) {
      case GameFiles::kReady:
        return {Utf8(game_data_root_), "Ready", true};
      case GameFiles::kUnsupported:
        return {Utf8(game_data_root_), "Unsupported version", false};
      case GameFiles::kUpdateUnsupported:
        return {Utf8(game_data_root_), "Unsupported Title Update", false};
      default:
        return {Utf8(game_data_root_), "Setup required", false};
    }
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
};

}  // namespace ssf2t

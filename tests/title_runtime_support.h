#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <rex/app/app.h>
#include <rex/cli.h>
#include <rex/kernel/recompiled_module.h>
#include <rex/kernel/title_runtime.h>
#include <rex/settings_registry.h>

namespace ssf2t::test {

// An app that needs no window, graphics or audio: only the runtime's modules start.
class HeadlessApp : public rex::app::App {
 public:
  explicit HeadlessApp(const char* name) : App(name), name_(name) {}

  bool Start(const std::vector<std::string>& options = {}) {
    const std::filesystem::path root = std::filesystem::temp_directory_path() / name_;
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    // As the port starts: no optional controller file and no log file of the runtime. An option may set either.
    if (!rex::GetSettingsRegistry().SetText(rex::SettingLayer::kTitle, "hid.sdl.mappings_file", "")) return false;
    std::vector<std::string> args{"--app.root=" + root.string(), "--log.file=false"};
    args.insert(args.end(), options.begin(), options.end());
    return static_cast<bool>(Init(rex::CLIArgList::Parse(args)));
  }

 private:
  std::string name_;
};

// Without an entry the runtime maps guest memory and reads no game file.
inline bool UseNoGameFiles() {
  return rex::GetSettingsRegistry().SetText(rex::SettingLayer::kRuntime, "title.entry", "").has_value();
}

// The module must outlive the runtime, so a test declares it before the runtime.
inline std::unique_ptr<rex::kernel::TitleRuntime> MakeTitleRuntime(rex::kernel::RecompiledModule& code) {
  auto runtime = std::make_unique<rex::kernel::TitleRuntime>();
  const auto selected = runtime->SetImageSelector(
      [&code](const rex::kernel::ImageQuery&) -> rex::Result<rex::kernel::IRecompiledImage*> {
        return static_cast<rex::kernel::IRecompiledImage*>(&code);
      });
  return selected ? std::move(runtime) : nullptr;
}

}  // namespace ssf2t::test

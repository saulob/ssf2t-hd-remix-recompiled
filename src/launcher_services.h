#pragma once

#include <rex/filesystem/file_system_factory.h>
#include <rex/module.h>

namespace ssf2t {

// The file system module, for the launcher: REX_INTERFACE finds it only after the game's window and renderer exist.
class LauncherServices final : public rex::Module {
 public:
  REX_MODULE_NAME("ssf2t_launcher_services")
  REX_NEEDS(rex::filesystem::IFileSystemFactory)

  [[nodiscard]] rex::Result<void> Connect(rex::IInterfaceFactory& factory) override {
    files_ = factory.Get<rex::filesystem::IFileSystemFactory>();
    return rex::Ok();
  }
  void Disconnect() override { files_ = nullptr; }

  rex::filesystem::IFileSystemFactory* files() const { return files_; }

 private:
  rex::filesystem::IFileSystemFactory* files_ = nullptr;
};

}  // namespace ssf2t

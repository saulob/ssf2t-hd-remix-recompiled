#pragma once

#include <filesystem>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>

namespace ssf2t::test {

// A new folder of one run alone: copies of a suite may run at once, and each removes only its own.
class OwnFolder {
 public:
  explicit OwnFolder(const std::filesystem::path& name) {
    namespace fs = std::filesystem;
    std::random_device random;
    for (int attempt = 0; attempt < 16; ++attempt) {
      fs::path folder = fs::temp_directory_path() / name;
      std::error_code ec;
#ifdef SSF2T_HAS_DEFECTS
      if (DEFECT(folder_shared)) {
        fs::create_directories(folder, ec);
        path_ = folder;
        return;
      }
#endif
      folder += "-" + std::to_string(random()) + std::to_string(random());
      if (fs::create_directory(folder, ec)) {
        path_ = folder;
        return;
      }
    }
    throw std::runtime_error("no folder of its own could be created");
  }
  OwnFolder(const OwnFolder&) = delete;
  OwnFolder& operator=(const OwnFolder&) = delete;
  ~OwnFolder() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }

  const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

}  // namespace ssf2t::test

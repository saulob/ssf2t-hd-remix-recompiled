#include "log_path.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <system_error>

#include "crash_dump_file.h"

namespace ssf2t {
namespace {

bool IsNumber(std::string_view text) {
  return !text.empty() && text.size() <= 9 &&
         std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// The number `text` starts with, which is taken off it.
std::optional<int> TakeNumber(std::string_view& text) {
  const size_t digits = std::min(text.find_first_not_of("0123456789"), text.size());
  const std::string_view number = text.substr(0, digits);
  if (!IsNumber(number)) return std::nullopt;
  text.remove_prefix(digits);
  return std::atoi(std::string(number).c_str());
}

}  // namespace

std::optional<SessionFile> ReadSessionFileName(std::string_view file, std::string_view name) {
  if (!file.starts_with(name) || !file.substr(name.size()).starts_with('_')) return std::nullopt;
  file.remove_prefix(name.size() + 1);
  const std::optional<int> session = TakeNumber(file);
  if (!session) return std::nullopt;
  if (file == ".log") return SessionFile{SessionFile::Kind::kLog, *session, 1};
  int number = 1;
  if (file.starts_with('_')) {
    file.remove_prefix(1);
    number = file.starts_with('0') ? 0 : TakeNumber(file).value_or(0);
    if (number < 2 || number > kMostDumpNames) return std::nullopt;
  }
  if (file == ".dmp") return SessionFile{SessionFile::Kind::kDump, *session, number};
  if (file == std::string(".dmp") + kPartialDumpSuffix) return SessionFile{SessionFile::Kind::kPartialDump, *session, number};
  return std::nullopt;
}

std::filesystem::path NextLogFile(const std::filesystem::path& folder, std::string_view name) {
  std::error_code ec;
  std::filesystem::create_directories(folder, ec);
  if (!std::filesystem::is_directory(folder, ec)) {
    return {};
  }
  const std::string prefix = std::string(name) + "_";
  int last = 0;
  for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
    const std::u8string file = entry.path().filename().u8string();
    if (const auto found = ReadSessionFileName(std::string(file.begin(), file.end()), name)) {
      last = std::max(last, found->session);
    }
  }
  char number[16];
  std::snprintf(number, sizeof(number), "%03d.log", last + 1);
  return folder / (prefix + number);
}

std::filesystem::path LogsFolder(const std::filesystem::path& port_folder,
                                 const std::filesystem::path& user_data_root,
                                 const std::filesystem::path& active_log, bool appimage) {
  if (!active_log.empty()) {
    std::error_code ec;
    const std::filesystem::path absolute = std::filesystem::absolute(active_log, ec);
    return (ec ? active_log : absolute).parent_path();
  }
  const std::filesystem::path portable = port_folder / "logs";
  if (!appimage) {
    return portable;
  }
  std::error_code ec;
  std::filesystem::create_directories(portable, ec);
  if (std::filesystem::is_directory(portable, ec)) {
    return portable;
  }
  return user_data_root / "logs";
}

}  // namespace ssf2t

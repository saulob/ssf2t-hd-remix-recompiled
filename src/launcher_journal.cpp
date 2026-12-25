#include "launcher_journal.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace ssf2t {
namespace {

constexpr size_t kMaxRecord = 512;

#if defined(_WIN32)

class FileJournal final : public RendererJournal {
 public:
  explicit FileJournal(const std::filesystem::path& file) {
    // Sharing only reads keeps every other launcher from owning the file.
    file_ = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file_ != INVALID_HANDLE_VALUE) {
      access_ = JournalAccess::kOwned;
    } else if (GetLastError() == ERROR_SHARING_VIOLATION) {
      access_ = JournalAccess::kBusy;
      file_ = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL, nullptr);
    }
  }

  ~FileJournal() override {
    if (file_ != INVALID_HANDLE_VALUE) {
      CloseHandle(file_);
    }
  }

  JournalAccess access() const override { return access_; }

  RendererRecord Read() const override {
    std::array<char, kMaxRecord> text;
    DWORD size = 0;
    if (file_ == INVALID_HANDLE_VALUE || !SetFilePointerEx(file_, {}, nullptr, FILE_BEGIN) ||
        !ReadFile(file_, text.data(), DWORD(text.size()), &size, nullptr)) {
      return {};
    }
    return ParseRecord({text.data(), size});
  }

  bool Write(const RendererRecord& record) override {
    const std::string text = RecordText(record);
    DWORD size = 0;
    return access_ == JournalAccess::kOwned && SetFilePointerEx(file_, {}, nullptr, FILE_BEGIN) &&
           SetEndOfFile(file_) && WriteFile(file_, text.data(), DWORD(text.size()), &size, nullptr) &&
           size == text.size() && FlushFileBuffers(file_);
  }

 private:
  HANDLE file_ = INVALID_HANDLE_VALUE;
  JournalAccess access_ = JournalAccess::kUnavailable;
};

#else

class FileJournal final : public RendererJournal {
 public:
  explicit FileJournal(const std::filesystem::path& file) {
    file_ = open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (file_ < 0) {
      return;
    }
    if (flock(file_, LOCK_EX | LOCK_NB) == 0) {
      access_ = JournalAccess::kOwned;
    } else if (errno == EWOULDBLOCK) {
      access_ = JournalAccess::kBusy;
    }
  }

  ~FileJournal() override {
    if (file_ >= 0) {
      close(file_);
    }
  }

  JournalAccess access() const override { return access_; }

  RendererRecord Read() const override {
    std::array<char, kMaxRecord> text;
    const ssize_t size = file_ < 0 ? -1 : pread(file_, text.data(), text.size(), 0);
    return size > 0 ? ParseRecord({text.data(), size_t(size)}) : RendererRecord{};
  }

  bool Write(const RendererRecord& record) override {
    const std::string text = RecordText(record);
    return access_ == JournalAccess::kOwned && ftruncate(file_, 0) == 0 &&
           pwrite(file_, text.data(), text.size(), 0) == ssize_t(text.size()) && fsync(file_) == 0;
  }

 private:
  int file_ = -1;
  JournalAccess access_ = JournalAccess::kUnavailable;
};

#endif

}  // namespace

std::filesystem::path RendererJournalPath(const std::filesystem::path& user_folder,
                                          const std::filesystem::path& program_folder) {
  // FNV-1a: the name tells installations apart without naming their folders.
  uint64_t hash = 0xcbf29ce484222325u;
  for (const auto unit : program_folder.lexically_normal().native()) {
    hash = (hash ^ uint64_t(unit)) * 0x100000001b3u;
  }
  char name[64];
  std::snprintf(name, sizeof name, "launcher-renderer-%016llx.txt", static_cast<unsigned long long>(hash));
  return user_folder / name;
}

std::unique_ptr<RendererJournal> OpenRendererJournal(const std::filesystem::path& file) {
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  return std::make_unique<FileJournal>(file);
}

}  // namespace ssf2t

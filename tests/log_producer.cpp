// A test program that only prints: numbered lines with their own checksum, so a reader can prove that nothing was lost,
// doubled, reordered or damaged. It uses neither the game nor ReXGlue.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <thread>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

using Clock = std::chrono::steady_clock;

const char* const kText[] = {"plain text of a log line", "ação é ótima, coração à vista", "日本語のログ出力", "中文日志输出",
                             "emoji 🎮🥊 and ✓"};

std::map<std::string, std::string> g_options;

long long Number(const char* name, long long fallback) {
  const auto found = g_options.find(name);
  return found == g_options.end() ? fallback : std::atoll(found->second.c_str());
}

std::string Text(const char* name, const char* fallback) {
  const auto found = g_options.find(name);
  return found == g_options.end() ? fallback : found->second;
}

bool Has(const char* name) { return g_options.count(name) != 0; }

void Write(bool error, const std::string& data) {
  size_t done = 0;
  while (done < data.size()) {
#ifdef _WIN32
    DWORD written = 0;
    if (!WriteFile(GetStdHandle(error ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE), data.data() + done,
                   static_cast<DWORD>(data.size() - done), &written, nullptr)) {
      std::_Exit(9);
    }
#else
    const ssize_t written = write(error ? 2 : 1, data.data() + done, data.size() - done);
    if (written < 0) std::_Exit(9);
#endif
    done += static_cast<size_t>(written);
  }
}

uint32_t Checksum(const std::string& text) {
  uint32_t value = 2166136261u;
  for (const unsigned char byte : text) value = (value ^ byte) * 16777619u;
  return value;
}

void Append(std::string& text, size_t bytes, size_t seed, bool unicode) {
  const size_t start = text.size();
  for (size_t word = seed; text.size() - start < bytes; ++word) {
    const std::string piece = kText[unicode ? word % 5 : 0];
    if (text.size() - start + piece.size() + 1 > bytes) {
      text.append(bytes - (text.size() - start), '.');
      break;
    }
    text += piece;
    text += ' ';
  }
}

// "@id|o|sequence|payload|checksum": the checksum covers everything before it.
std::string Line(const std::string& id, bool error, long long sequence, size_t bytes, bool unicode) {
  char head[96];
  std::snprintf(head, sizeof(head), "@%s|%c|%08lld|", id.c_str(), error ? 'e' : 'o', sequence);
  std::string line = head;
  const size_t fixed = line.size() + 9;
  Append(line, bytes > fixed ? bytes - fixed : 1, static_cast<size_t>(sequence), unicode);
  char tail[16];
  std::snprintf(tail, sizeof(tail), "|%08x", Checksum(line));
  return line + tail;
}

void Sleep(long long milliseconds) {
  if (milliseconds > 0) std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

// A program that outlives this one with the same stdout and stderr.
void StartChild(const char* self, const std::string& arguments, bool wait) {
#ifdef _WIN32
  std::string command = "\"" + std::string(self) + "\" " + arguments;
  STARTUPINFOA startup = {};
  startup.cb = sizeof(startup);
  startup.dwFlags = STARTF_USESTDHANDLES;
  startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
  startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
  SetHandleInformation(startup.hStdOutput, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
  SetHandleInformation(startup.hStdError, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
  PROCESS_INFORMATION process = {};
  if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
    std::_Exit(8);
  }
  if (wait) WaitForSingleObject(process.hProcess, INFINITE);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
#else
  const pid_t child = fork();
  if (child == 0) {
    const std::string command = "exec \"$0\" " + arguments;
    execl("/bin/sh", "sh", "-c", command.c_str(), self, static_cast<char*>(nullptr));
    std::_Exit(8);
  }
  if (wait) waitpid(child, nullptr, 0);
#endif
}

void WritePid(const std::string& path) {
  if (path.empty()) return;
  // Several processes add their line at the same time: each write must go to the end by itself.
#ifdef _WIN32
  const std::string line = std::to_string(GetCurrentProcessId()) + "\n";
  const HANDLE file = CreateFileA(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
  DWORD written = 0;
  if (file == INVALID_HANDLE_VALUE || !WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written, nullptr)) std::_Exit(7);
  CloseHandle(file);
#else
  const std::string line = std::to_string(getpid()) + "\n";
  const int file = open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
  if (file < 0 || write(file, line.data(), line.size()) < 0) std::_Exit(7);
  close(file);
#endif
}

void PrintLines() {
  const std::string id = Text("id", "p");
  const size_t bytes = static_cast<size_t>(Number("line-bytes", 200));
  const long long total = Number("bytes", 0);
  const long long lines = total ? (total + static_cast<long long>(bytes)) / (static_cast<long long>(bytes) + 1) : Number("lines", 0);
  const long long stderr_every = Number("stderr-every", 0);
  const long long burst = Number("burst", 0);
  // As stdio does it: blocks that end anywhere in a line. 0 writes every line by itself.
  const size_t block = static_cast<size_t>(Number("block", 4096));
  const long long seconds = Number("seconds", 0);
  // With "burst": the file that ends the output before "seconds" do.
  const std::string until = Text("until", "");
  const std::string end = Has("crlf") ? "\r\n" : Has("cr") ? "\r" : "\n";
  const bool ansi = Has("ansi");
  const auto started = Clock::now();
  std::string held[2];
  long long sequence[2] = {0, 0};
  for (long long index = 0; seconds ? Clock::now() - started < std::chrono::seconds(seconds) : index < lines; ++index) {
    const bool error = stderr_every && index % stderr_every == stderr_every - 1;
    std::string line = Line(id, error, sequence[error]++, bytes, Has("unicode"));
    if (ansi) line = "\x1b[3" + std::to_string(index % 8) + "m" + line + "\x1b[0m";
    if (!Has("no-final-newline") || index + 1 < lines) line += end;
    held[error] += line;
    if (held[error].size() >= block) {
      const size_t whole = block ? held[error].size() / block * block : held[error].size();
      Write(error, held[error].substr(0, whole));
      held[error].erase(0, whole);
    }
    if (burst && index % burst == burst - 1) {
      for (const bool stream : {false, true}) Write(stream, std::exchange(held[stream], {}));
      if (!until.empty() && std::ifstream(until)) break;
      Sleep(Number("pause", 100));
    }
  }
  for (const bool error : {false, true}) Write(error, held[error]);
}

}  // namespace

int main(int count, char** arguments) {
  for (int index = 1; index < count; ++index) {
    const std::string argument = arguments[index];
    if (argument.rfind("--", 0) != 0) return 2;
    const size_t equals = argument.find('=');
    g_options[argument.substr(2, equals == std::string::npos ? equals : equals - 2)] =
        equals == std::string::npos ? "1" : argument.substr(equals + 1);
  }
  const auto started = Clock::now();
  WritePid(Text("pid", ""));
  Sleep(Number("delay", 0));
  if (Has("child")) StartChild(arguments[0], Text("child", ""), false);
  // The program between the two is gone at once, so nothing links the last one to this process any more.
  if (Has("orphan")) StartChild(arguments[0], "\"--child=" + Text("orphan", "") + "\"", true);
  PrintLines();
  if (Has("invalid")) Write(false, "bytes \xE9\x8C that are not text \xC3\xA9 end\n");
  if (Has("fail")) Write(Has("fail-stderr"), "FAIL: " + Text("fail", "") + (Has("no-final-newline") ? "" : "\n"));
  if (Has("times")) {
    if (FILE* file = std::fopen(Text("times", "").c_str(), "wb")) {
      std::fprintf(file, "%.3f", std::chrono::duration<double>(Clock::now() - started).count());
      std::fclose(file);
    }
  }
  Sleep(1000 * Number("hang", 0));
  if (Has("crash")) std::abort();
  std::_Exit(static_cast<int>(Number("exit", 0)));
}

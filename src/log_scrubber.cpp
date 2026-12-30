#include "log_scrubber.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>

#include "local_session.h"
#include "online/identity.h"
#include "updater/sha256.h"

namespace ssf2t {
namespace {

constexpr std::string_view kHome = "<home>";
constexpr std::string_view kInstall = "<install>";
constexpr std::string_view kFolder = "<folder>";
constexpr std::string_view kNetworkPath = "<network-path>";
constexpr std::string_view kUser = "<user>";
constexpr std::string_view kComputer = "<computer>";
constexpr std::string_view kSecret = "<secret>";
constexpr std::string_view kOwnCode = "<own-code>";
constexpr std::string_view kFriendCode = "<friend-code>";
constexpr std::string_view kPlayerName = "<name>";
constexpr std::string_view kIpv4 = "<ipv4>";
constexpr std::string_view kIpv6 = "<ipv6>";

constexpr std::string_view kSecretWords[] = {
    "secret",       "password",   "passwd",     "passphrase", "pwd",          "token",   "api_key",
    "apikey",       "api-key",    "access_key", "private_key", "session_key", "cookie",  "credential",
    "relay_token",  "relay-token", "receipt",   "friend_code", "friend-code", "friend code",
};

// Identifiers of a match or an invitation: they let someone join or follow it.
constexpr std::string_view kIdentifierLabels[] = {"session=", "session_id=", "match=", "invite="};

// Default account and machine names: they say nothing about a person and are ordinary words in a log.
constexpr std::string_view kGenericNames[] = {"admin", "administrator", "deck",   "default", "game", "guest",     "localhost",
                                              "owner", "player",        "public", "root",    "steam", "steamdeck", "user"};

constexpr std::string_view kSystemFolders[] = {"windows", "program files", "program files (x86)", "programdata"};

// A dotted number straight after one of these is a version, not an address.
constexpr std::string_view kVersionWords[] = {"amd",     "api",    "build",   "driver", "glibc", "intel", "kernel", "mesa",
                                              "nvidia",  "port",   "radeon",  "release", "rexglue", "runtime", "sdk", "ver",
                                              "version", "vulkan"};

constexpr std::string_view kProfileRoots[] = {"/var/home/", "/run/media/", "/home/", "/Users/", "/media/"};

constexpr std::string_view kPosixSystemRoots[] = {"bin", "boot", "dev", "etc",  "lib", "lib32", "lib64", "nix", "opt", "proc",
                                                  "run", "sbin", "snap", "sys", "tmp", "usr",   "var"};

constexpr std::string_view kFriendCodeAlphabet = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

char Folded(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool IsHex(char c) { return IsDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool IsWord(char c) { return IsDigit(c) || IsLetter(c) || c == '_' || static_cast<unsigned char>(c) >= 0x80; }
bool IsSeparator(char c) { return c == '\\' || c == '/'; }
bool IsBlank(char c) { return c == ' ' || c == '\t'; }

bool StartsFolded(std::string_view text, std::string_view prefix) {
  return text.size() >= prefix.size() &&
         std::equal(prefix.begin(), prefix.end(), text.begin(), [](char a, char b) { return Folded(a) == Folded(b); });
}

bool StandsAlone(std::string_view text, size_t at, size_t size) {
  return (at == 0 || !IsWord(text[at - 1])) && (at + size >= text.size() || !IsWord(text[at + size]));
}

bool InsidePlaceholder(std::string_view text, size_t at, size_t size) {
  return at > 0 && text[at - 1] == '<' && at + size < text.size() && text[at + size] == '>';
}

std::string ReplaceWord(std::string_view line, std::string_view word, std::string_view with) {
  std::string out;
  out.reserve(line.size());
  for (size_t i = 0; i < line.size();) {
    if (StartsFolded(line.substr(i), word) && StandsAlone(line, i, word.size()) && !InsidePlaceholder(line, i, word.size())) {
      out += with;
      i += word.size();
    } else {
      out += line[i++];
    }
  }
  return out;
}

// The length of `folder` at the start of `text`, in any case and with either separator, doubled or not; 0 when it is
// not there. A longer last name (`Users\Ann2` for `Users\Ann`) does not count.
size_t FolderLength(std::string_view text, std::string_view folder) {
  size_t t = 0, f = 0;
  while (f < folder.size()) {
    if (t >= text.size()) return 0;
    if (IsSeparator(folder[f])) {
      if (!IsSeparator(text[t])) return 0;
      while (t < text.size() && IsSeparator(text[t])) ++t;
      while (f < folder.size() && IsSeparator(folder[f])) ++f;
    } else {
      if (Folded(text[t]) != Folded(folder[f])) return 0;
      ++t;
      ++f;
    }
  }
  return t < text.size() && IsWord(text[t]) ? 0 : t;
}

struct KnownFolder {
  std::string path;
  std::string_view token;
};

std::vector<KnownFolder> KnownFolders(const PrivateFacts& facts) {
  std::vector<KnownFolder> folders;
  const auto add = [&folders](const std::vector<std::string>& paths, std::string_view token) {
    for (std::string path : paths) {
      while (!path.empty() && IsSeparator(path.back())) path.pop_back();
      if (path.size() >= 3) folders.push_back({std::move(path), token});
    }
  };
  add(facts.profile_folders, kHome);
  add(facts.install_folders, kInstall);
  // The longest first: the install folder is often inside the profile, and each log path should name the nearest.
  std::stable_sort(folders.begin(), folders.end(),
                   [](const KnownFolder& a, const KnownFolder& b) { return a.path.size() > b.path.size(); });
  return folders;
}

std::string ReplaceKnownFolders(std::string_view line, const std::vector<KnownFolder>& folders) {
  std::string out;
  out.reserve(line.size());
  for (size_t i = 0; i < line.size();) {
    size_t matched = 0;
    std::string_view token;
    if (i == 0 || !IsWord(line[i - 1])) {
      for (const KnownFolder& folder : folders) {
        matched = FolderLength(line.substr(i), folder.path);
        if (matched) {
          token = folder.token;
          break;
        }
      }
    }
    if (matched) {
      out += token;
      i += matched;
    } else {
      out += line[i++];
    }
  }
  return out;
}

// Where a name in a path ends: the next separator, or something no folder name holds in a log.
size_t NameEnd(std::string_view line, size_t at) {
  size_t i = at;
  while (i < line.size() && !IsSeparator(line[i]) && line[i] != '"' && line[i] != ':' && line[i] != ',' && line[i] != ')' &&
         line[i] != '<' && line[i] != '>') {
    ++i;
  }
  return i;
}

size_t SkipSeparators(std::string_view line, size_t at) {
  while (at < line.size() && IsSeparator(line[at])) ++at;
  return at;
}

std::optional<size_t> WindowsProfileEnd(std::string_view line, size_t at) {
  if (at + 3 >= line.size() || !IsLetter(line[at]) || line[at + 1] != ':' || !IsSeparator(line[at + 2])) return std::nullopt;
  if (at > 0 && IsWord(line[at - 1])) return std::nullopt;
  const size_t users = SkipSeparators(line, at + 2);
  if (!StartsFolded(line.substr(users), "users") || users + 5 >= line.size() || !IsSeparator(line[users + 5])) return std::nullopt;
  return NameEnd(line, SkipSeparators(line, users + 5));
}

std::optional<size_t> PosixProfileEnd(std::string_view line, size_t at) {
  if (line[at] != '/' || (at > 0 && (IsWord(line[at - 1]) || line[at - 1] == '.'))) return std::nullopt;
  for (const std::string_view root : kProfileRoots) {
    if (line.substr(at).starts_with(root) && at + root.size() < line.size()) return NameEnd(line, at + root.size());
  }
  return std::nullopt;
}

// True after a replaced folder: JSON doubles a path's separators, so `<home>\\x.ini` is not a share.
bool FollowsReplacedFolder(std::string_view line, size_t at) {
  const std::string_view before = line.substr(0, at);
  return before.ends_with(kHome) || before.ends_with(kInstall);
}

// True when the punctuation at `at` is part of a folder name: a separator follows, before any other path starts.
bool FolderContinues(std::string_view line, size_t at) {
  constexpr std::string_view kStops = "\"<>|*?";
  for (size_t i = at; i < line.size() && kStops.find(line[i]) == std::string_view::npos; ++i) {
    if (!IsSeparator(line[i])) continue;
    const bool drive = i >= 2 && line[i - 1] == ':' && IsLetter(line[i - 2]);
    return !drive && !IsBlank(line[i - 1]);
  }
  return false;
}

// Paths in a log run to the end of the line, a quote, or the words after them.
size_t PathEnd(std::string_view line, size_t at) {
  constexpr std::string_view kStops = "\"<>|*?";
  for (size_t i = at; i < line.size(); ++i) {
    if (kStops.find(line[i]) != std::string_view::npos) return i;
    const bool closes = line[i] == ':' || line[i] == ',' || line[i] == ';';
    const bool soft_stop = (closes && i + 1 < line.size() && line[i + 1] == ' ') ||
                           (line[i] == ' ' && i + 1 < line.size() && line[i + 1] == '(');
    if (soft_stop && !FolderContinues(line, i)) return i;
  }
  return line.size();
}

// Where the last name of the path in [at, end) starts, on the separators before it.
size_t LastNameStart(std::string_view line, size_t at, size_t end) {
  while (end > at && IsSeparator(line[end - 1])) --end;
  const size_t separator = line.substr(at, end - at).find_last_of("\\/");
  if (separator == std::string_view::npos) return end;
  size_t start = at + separator;
  while (start > at && IsSeparator(line[start - 1])) --start;
  return start;
}

// The end of the folders of `\\server\share\...` starting at `at`, plain or JSON-escaped, or nullopt. `\\?\C:\` is a
// local path.
std::optional<size_t> NetworkPathEnd(std::string_view line, size_t at) {
  if (!line.substr(at).starts_with("\\\\")) return std::nullopt;
  const size_t server = SkipSeparators(line, at);
  if (server >= line.size() || !IsWord(line[server])) return std::nullopt;
  if (at > 0 && (IsWord(line[at - 1]) || line[at - 1] == ':' || IsSeparator(line[at - 1]))) return std::nullopt;
  if (FollowsReplacedFolder(line, at)) return std::nullopt;
  const size_t host = NameEnd(line, server);
  if (host >= line.size() || !IsSeparator(line[host])) return host;
  const size_t share = NameEnd(line, SkipSeparators(line, host));
  return std::max(share, LastNameStart(line, share, PathEnd(line, share)));
}

std::string ReplaceProfilePaths(std::string_view line) {
  std::string out;
  out.reserve(line.size());
  for (size_t i = 0; i < line.size();) {
    if (const auto end = WindowsProfileEnd(line, i)) {
      out += kHome;
      i = *end;
    } else if (const auto end = PosixProfileEnd(line, i)) {
      out += kHome;
      i = *end;
    } else if (const auto end = NetworkPathEnd(line, i)) {
      out += kNetworkPath;
      i = *end;
    } else {
      out += line[i++];
    }
  }
  return out;
}

bool IsSystemFolder(std::string_view path_after_drive) {
  return std::any_of(std::begin(kSystemFolders), std::end(kSystemFolders), [&](std::string_view folder) {
    if (!StartsFolded(path_after_drive, folder)) return false;
    return path_after_drive.size() == folder.size() || IsSeparator(path_after_drive[folder.size()]);
  });
}

// A mount point or other root folder can be named after a person; the system's cannot.
bool StartsPosixFolder(std::string_view line, size_t at) {
  if (line[at] != '/' || at + 1 >= line.size() || !IsWord(line[at + 1])) return false;
  if (at > 0 && !IsBlank(line[at - 1]) && line[at - 1] != '"' && line[at - 1] != '\'' && line[at - 1] != '(' && line[at - 1] != '=') {
    return false;
  }
  const size_t name = at + 1, end = NameEnd(line, name);
  if (end >= line.size() || !IsSeparator(line[end])) return false;
  const std::string_view root = line.substr(name, end - name);
  return std::none_of(std::begin(kPosixSystemRoots), std::end(kPosixSystemRoots), [&](std::string_view system) {
    return system.size() == root.size() && StartsFolded(root, system);
  });
}

// A folder outside the system's can be named after anyone, and only the file's own name helps a diagnosis.
std::string ReplaceLocalFolders(std::string_view line) {
  std::string out;
  out.reserve(line.size());
  for (size_t i = 0; i < line.size();) {
    const bool drive = i + 2 < line.size() && IsLetter(line[i]) && line[i + 1] == ':' && IsSeparator(line[i + 2]) &&
                       (i == 0 || !IsWord(line[i - 1]));
    if (!drive && !StartsPosixFolder(line, i)) {
      out += line[i++];
      continue;
    }
    const size_t start = drive ? SkipSeparators(line, i + 2) : i + 1, end = PathEnd(line, start);
    if (drive && IsSystemFolder(line.substr(start, end - start))) {
      out += line.substr(i, end - i);
    } else {
      size_t last = end;
      while (last > start && IsSeparator(line[last - 1])) --last;
      const std::string_view path = line.substr(start, last - start);
      const size_t separator = path.find_last_of("\\/");
      out += kFolder;
      if (separator != std::string_view::npos) {
        out += path.substr(separator);
      } else {
        out += line[start - 1];
        out += path;
      }
    }
    i = end;
  }
  return out;
}

bool EndsSecret(char c) {
  return IsBlank(c) || c == '"' || c == '\'' || c == ',' || c == ';' || c == '&' || c == ')' || c == '}' || c == ']';
}

// After a secret's name: `name = value`, `"name":"value"` and the like. The value's start, or nullopt.
std::optional<size_t> ValueAfterName(std::string_view line, size_t at) {
  while (at < line.size() && (IsWord(line[at]) || line[at] == '-')) ++at;
  if (at < line.size() && (line[at] == '"' || line[at] == '\'')) ++at;
  while (at < line.size() && IsBlank(line[at])) ++at;
  if (at >= line.size() || (line[at] != '=' && line[at] != ':')) return std::nullopt;
  ++at;
  while (at < line.size() && IsBlank(line[at])) ++at;
  if (at < line.size() && (line[at] == '"' || line[at] == '\'')) ++at;
  return at < line.size() && !EndsSecret(line[at]) ? std::optional<size_t>(at) : std::nullopt;
}

size_t SecretWordSize(std::string_view text) {
  for (const std::string_view word : kSecretWords) {
    if (StartsFolded(text, word)) return word.size();
  }
  return 0;
}

size_t WebTokenLength(std::string_view text) {
  if (!text.starts_with("eyJ")) return 0;
  size_t i = 0, dots = 0;
  for (; i < text.size() && (IsWord(text[i]) || text[i] == '-' || text[i] == '.'); ++i) dots += text[i] == '.';
  return dots >= 2 && i >= 24 ? i : 0;
}

// 64 hex digits: the online token, the hash the service keeps of it, a report's receipt.
size_t LongHexLength(std::string_view text) {
  constexpr size_t kDigits = 64;
  size_t i = 0;
  while (i < text.size() && IsHex(text[i])) ++i;
  return i >= kDigits && (i == text.size() || !IsWord(text[i])) ? i : 0;
}

std::string MaskLabelledSecrets(std::string_view line) {
  std::string out;
  out.reserve(line.size());
  for (size_t i = 0; i < line.size();) {
    const std::string_view rest = line.substr(i);
    const bool at_word = i == 0 || !IsWord(line[i - 1]);
    if (at_word && StartsFolded(rest, "authorization")) {
      if (const auto value = ValueAfterName(line, i)) {
        out += line.substr(i, *value - i);
        out += kSecret;
        return out;
      }
    }
    if (at_word && StartsFolded(rest, "bearer ")) {
      size_t end = i + 7;
      while (end < line.size() && !EndsSecret(line[end])) ++end;
      out += line.substr(i, 7);
      out += kSecret;
      i = end;
      continue;
    }
    if (at_word) {
      if (const size_t size = WebTokenLength(rest)) {
        out += kSecret;
        i += size;
        continue;
      }
      if (const size_t size = LongHexLength(rest)) {
        out += kSecret;
        i += size;
        continue;
      }
    }
    const size_t word = at_word ? SecretWordSize(rest) : 0;
    if (word) {
      if (const auto value = ValueAfterName(line, i + word)) {
        size_t end = *value;
        while (end < line.size() && !EndsSecret(line[end])) ++end;
        out += line.substr(i, *value - i);
        out += kSecret;
        i = end;
        continue;
      }
    }
    out += line[i++];
  }
  return out;
}

// `session=3f9a...`: the value of a label, when it is long enough to be an identifier and not a count.
std::string MaskIdentifiers(std::string_view line, std::string_view label) {
  constexpr size_t kShortestIdentifier = 8;
  std::string out;
  out.reserve(line.size());
  for (size_t i = 0; i < line.size();) {
    if (line.substr(i).starts_with(label) && (i == 0 || !IsWord(line[i - 1]))) {
      size_t end = i + label.size();
      while (end < line.size() && IsWord(line[end])) ++end;
      if (end - i - label.size() >= kShortestIdentifier) {
        out += label;
        out += '<';
        out += label.substr(0, label.size() - 1);
        out += '>';
        i = end;
        continue;
      }
    }
    out += line[i++];
  }
  return out;
}

bool IsFriendCode(std::string_view text) {
  constexpr size_t kLength = 9;
  if (text.size() < kLength || text[4] != '-') return false;
  if (text.size() > kLength && (IsWord(text[kLength]) || text[kLength] == '-')) return false;
  for (size_t i = 0; i < kLength; ++i) {
    if (i == 4) continue;
    if (kFriendCodeAlphabet.find(text[i]) == std::string_view::npos) return false;
  }
  return true;
}

// XXXX-XXXX in the Friend Code alphabet. The player's own code and other players' are told apart; neither is needed to
// diagnose a report, since the service keeps no report against a code.
std::string MaskFriendCodes(std::string_view line, const PrivateFacts& facts) {
  std::string out;
  out.reserve(line.size());
  for (size_t i = 0; i < line.size();) {
    const bool clear_start = i == 0 || (!IsWord(line[i - 1]) && line[i - 1] != '-');
    if (clear_start && IsFriendCode(line.substr(i))) {
      const std::string_view code = line.substr(i, 9);
      const bool own = std::any_of(facts.own_codes.begin(), facts.own_codes.end(), [&](const std::string& mine) {
        return mine.size() == code.size() && StartsFolded(code, mine);
      });
      out += own ? kOwnCode : kFriendCode;
      i += 9;
    } else {
      out += line[i++];
    }
  }
  return out;
}

// The size of the dotted address at the start of `text`, or 0.
size_t Ipv4Size(std::string_view text) {
  size_t i = 0;
  for (int octet = 0; octet < 4; ++octet) {
    size_t digits = 0;
    int value = 0;
    while (i < text.size() && IsDigit(text[i]) && digits < 4) {
      value = value * 10 + (text[i] - '0');
      ++i;
      ++digits;
    }
    if (digits == 0 || digits > 3 || value > 255) return 0;
    if (octet < 3) {
      if (i >= text.size() || text[i] != '.') return 0;
      ++i;
    }
  }
  if (i < text.size() && IsWord(text[i])) return 0;
  if (i + 1 < text.size() && text[i] == '.' && IsDigit(text[i + 1])) return 0;
  return i;
}

bool FollowsVersionWord(std::string_view line, size_t at) {
  while (at > 0 && (IsBlank(line[at - 1]) || line[at - 1] == '(' || line[at - 1] == '=')) --at;
  const size_t end = at;
  while (at > 0 && IsLetter(line[at - 1])) --at;
  std::string word(line.substr(at, end - at));
  std::transform(word.begin(), word.end(), word.begin(), Folded);
  return std::find(std::begin(kVersionWords), std::end(kVersionWords), word) != std::end(kVersionWords);
}

bool IsLocalIpv4(std::string_view address) { return address.starts_with("0.") || address.starts_with("127."); }

// Whether `text`, made only of hex digits, colons and dots, is an IPv6 address other than the unspecified or loopback one.
bool IsIpv6(std::string_view text) {
  if (text == "::" || text == "::1") return false;
  const size_t gap = text.find("::");
  if (gap != std::string_view::npos && text.find("::", gap + 1) != std::string_view::npos) return false;
  if (std::none_of(text.begin(), text.end(), IsDigit)) return false;
  int groups = 0;
  for (size_t i = 0; i < text.size();) {
    if (text[i] == ':') {
      ++i;
      continue;
    }
    size_t end = i;
    while (end < text.size() && text[end] != ':') ++end;
    const std::string_view group = text.substr(i, end - i);
    const bool last = end == text.size();
    if (group.find('.') != std::string_view::npos) {
      if (!last || Ipv4Size(group) != group.size()) return false;
      groups += 2;
    } else {
      if (group.size() > 4 || !std::all_of(group.begin(), group.end(), IsHex)) return false;
      ++groups;
    }
    i = end;
  }
  return gap == std::string_view::npos ? groups == 8 : groups <= 7;
}

// The size of the IPv6 address at the start of `text`, with its zone, or 0.
size_t Ipv6Size(std::string_view text) {
  size_t end = 0;
  while (end < text.size() && (IsHex(text[end]) || text[end] == ':' || text[end] == '.')) ++end;
  while (end > 0 && (text[end - 1] == '.' || (text[end - 1] == ':' && !(end >= 2 && text[end - 2] == ':')))) --end;
  if (end >= 3 && !IsIpv6(text.substr(0, end))) {
    // `address:port`, which a log prints without brackets.
    const size_t colon = text.substr(0, end).rfind(':');
    const std::string_view port = text.substr(colon + 1, end - colon - 1);
    if (colon != std::string_view::npos && std::all_of(port.begin(), port.end(), IsDigit)) end = colon;
  }
  if (end < 3 || !IsIpv6(text.substr(0, end))) return 0;
  if (end < text.size() && text[end] == '%') {
    size_t zone = end + 1;
    while (zone < text.size() && (IsWord(text[zone]) || text[zone] == '.' || text[zone] == '-')) ++zone;
    return zone > end + 1 ? zone : 0;
  }
  return end < text.size() && IsWord(text[end]) ? 0 : end;
}

std::string MaskAddresses(std::string_view line) {
  std::string out;
  out.reserve(line.size());
  for (size_t i = 0; i < line.size();) {
    const char previous = i > 0 ? line[i - 1] : ' ';
    const bool clear_start = !IsWord(previous) && previous != '.' && (IsHex(line[i]) || line[i] == ':');
    if (clear_start && previous != ':') {
      if (const size_t size = Ipv6Size(line.substr(i))) {
        out += kIpv6;
        i += size;
        continue;
      }
    }
    if (clear_start) {
      if (const size_t size = Ipv4Size(line.substr(i))) {
        if (IsLocalIpv4(line.substr(i)) || FollowsVersionWord(line, i)) {
          out += line.substr(i, size);
        } else {
          out += kIpv4;
        }
        i += size;
        continue;
      }
    }
    out += line[i++];
  }
  return out;
}

bool WorthMatching(std::string_view name) {
  constexpr size_t kShortestName = 2;
  if (name.size() < kShortestName) return false;
  return std::none_of(std::begin(kGenericNames), std::end(kGenericNames), [&](std::string_view generic) {
    return generic.size() == name.size() && StartsFolded(name, generic);
  });
}

size_t Utf8SequenceSize(std::string_view text) {
  const auto byte = [&](size_t i) { return static_cast<unsigned char>(text[i]); };
  const unsigned char lead = byte(0);
  if (lead < 0x80) return 1;
  const size_t size = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC2 ? 2 : 0;
  if (size == 0 || lead > 0xF4 || text.size() < size) return 0;
  for (size_t i = 1; i < size; ++i) {
    if ((byte(i) & 0xC0) != 0x80) return 0;
  }
  if ((lead == 0xE0 && byte(1) < 0xA0) || (lead == 0xED && byte(1) > 0x9F) || (lead == 0xF0 && byte(1) < 0x90) ||
      (lead == 0xF4 && byte(1) > 0x8F)) {
    return 0;
  }
  return size;
}

std::string CleanCharacters(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size();) {
    const size_t size = Utf8SequenceSize(text.substr(i));
    const char c = text[i];
    if (size == 0) {
      out += '?';
      ++i;
    } else if (size == 1) {
      const bool control = (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) && c != '\n' && c != '\t';
      if (!control) out += c;
      ++i;
    } else {
      const bool c1_control = static_cast<unsigned char>(c) == 0xC2 && static_cast<unsigned char>(text[i + 1]) < 0xA0;
      if (!c1_control) out += text.substr(i, size);
      i += size;
    }
  }
  return out;
}

struct KnownName {
  std::string_view name;
  std::string_view token;
};

// The longest first: an account named like the start of the computer's name must not split it.
std::vector<KnownName> KnownNames(const PrivateFacts& facts) {
  std::vector<KnownName> names;
  const auto add = [&names](const std::vector<std::string>& list, std::string_view token) {
    for (const std::string& name : list) {
      if (WorthMatching(name)) names.push_back({name, token});
    }
  };
  add(facts.user_names, kUser);
  add(facts.machine_names, kComputer);
  add(facts.player_names, kPlayerName);
  std::stable_sort(names.begin(), names.end(), [](const KnownName& a, const KnownName& b) { return a.name.size() > b.name.size(); });
  return names;
}

// An earlier online name is no longer a known one, so the sign-in line loses whatever name it carries.
std::string MaskSignInName(std::string line) {
  constexpr std::string_view kName = " name=";
  if (line.find("online signed in") == std::string::npos) return line;
  const size_t label = line.find(kName);
  const size_t end = line.rfind(" code=");
  if (label == std::string::npos || end == std::string::npos || end < label + kName.size()) return line;
  return line.replace(label + kName.size(), end - label - kName.size(), kPlayerName);
}

std::string ScrubLine(std::string_view raw, const PrivateFacts& facts, const std::vector<KnownFolder>& folders,
                      const std::vector<KnownName>& names) {
  std::string line(raw);
  for (const std::string& secret : facts.secrets) {
    if (!secret.empty()) line = ReplaceWord(line, secret, kSecret);
  }
  line = ReplaceKnownFolders(line, folders);
  line = ReplaceProfilePaths(line);
  line = ReplaceLocalFolders(line);
  line = MaskLabelledSecrets(line);
  for (const std::string_view label : kIdentifierLabels) line = MaskIdentifiers(line, label);
  line = MaskFriendCodes(line, facts);
  line = MaskAddresses(line);
  line = MaskSignInName(std::move(line));
  for (const KnownName& known : names) line = ReplaceWord(line, known.name, known.token);
  return line;
}

void AddOnce(std::vector<std::string>& list, std::string value) {
  if (!value.empty() && std::find(list.begin(), list.end(), value) == list.end()) list.push_back(std::move(value));
}

std::string EnvironmentValue(const char* name) { return local_session::EnvironmentUtf8(name); }

std::string Narrow(const std::filesystem::path& path) {
  const std::u8string text = path.u8string();
  return std::string(text.begin(), text.end());
}

std::string LastFolderName(const std::string& folder) {
  size_t end = folder.size();
  while (end > 0 && IsSeparator(folder[end - 1])) --end;
  const size_t start = folder.find_last_of("\\/", end == 0 ? 0 : end - 1);
  return folder.substr(start == std::string::npos ? 0 : start + 1, end - (start == std::string::npos ? 0 : start + 1));
}

std::string FirstLine(const std::filesystem::path& file) {
  std::ifstream in(file);
  std::string line;
  std::getline(in, line);
  if (!line.empty() && line.back() == '\r') line.pop_back();
  return line;
}

void AddSystemFacts(PrivateFacts& facts) {
  AddOnce(facts.user_names, EnvironmentValue("USERNAME"));
  AddOnce(facts.user_names, EnvironmentValue("USER"));
  AddOnce(facts.user_names, EnvironmentValue("LOGNAME"));
  AddOnce(facts.machine_names, EnvironmentValue("COMPUTERNAME"));
  AddOnce(facts.machine_names, EnvironmentValue("USERDOMAIN"));
  AddOnce(facts.machine_names, EnvironmentValue("HOSTNAME"));
  AddOnce(facts.machine_names, FirstLine("/etc/hostname"));
  AddOnce(facts.profile_folders, EnvironmentValue("USERPROFILE"));
  AddOnce(facts.profile_folders, EnvironmentValue("HOME"));
  for (const std::string& folder : facts.profile_folders) AddOnce(facts.user_names, LastFolderName(folder));
}

}  // namespace

PrivateFacts GatherPrivateFacts(const std::vector<std::filesystem::path>& install_folders, const std::filesystem::path& user_dir,
                                const std::string& online_name, const std::vector<std::string>& local_player_names) {
  PrivateFacts facts;
  AddSystemFacts(facts);
  for (const std::filesystem::path& folder : install_folders) AddOnce(facts.install_folders, Narrow(folder));
  AddOnce(facts.install_folders, Narrow(user_dir));
  AddOnce(facts.player_names, online_name);
  for (const std::string& name : local_player_names) AddOnce(facts.player_names, name);
  const online::Identity identity = online::LoadExistingIdentity(user_dir);
  if (identity.ok()) {
    AddOnce(facts.secrets, identity.token);
    AddOnce(facts.secrets, trg::update::Sha256Hex("ssf2t-token:" + identity.token));
    AddOnce(facts.own_codes, identity.player_id);
  }
  return facts;
}

std::string ScrubText(std::string_view text, const PrivateFacts& facts) {
  const std::vector<KnownFolder> folders = KnownFolders(facts);
  const std::vector<KnownName> names = KnownNames(facts);
  std::string out;
  out.reserve(text.size());
  size_t start = 0;
  while (start <= text.size()) {
    const size_t end = std::min(text.find('\n', start), text.size());
    std::string_view line = text.substr(start, end - start);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    out += ScrubLine(line, facts, folders, names);
    if (end == text.size()) break;
    out += '\n';
    start = end + 1;
  }
  return CleanCharacters(out);
}

}  // namespace ssf2t

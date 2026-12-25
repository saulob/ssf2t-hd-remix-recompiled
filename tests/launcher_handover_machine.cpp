#include "updater/sha256.h"

// The settings code hashes the game's files for its log, which these suites have not got.
namespace trg::update {
std::string Sha256FileHex(const std::filesystem::path&, std::string&) { return {}; }
}  // namespace trg::update

#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include "launcher_renderer.h"

namespace ssf2t {

// The journal of the installation in `program_folder`, kept in the player's data folder.
std::filesystem::path RendererJournalPath(const std::filesystem::path& user_folder,
                                          const std::filesystem::path& program_folder);

// Never null. The process that owns the file holds a system lock on it, which ends with the process.
std::unique_ptr<RendererJournal> OpenRendererJournal(const std::filesystem::path& file);

}  // namespace ssf2t

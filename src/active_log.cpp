#include "active_log.h"

#include "log_filter.h"

namespace ssf2t {

std::filesystem::path ActiveLogFile() { return SessionLogFile(); }

}  // namespace ssf2t

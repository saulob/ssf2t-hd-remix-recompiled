#pragma once

#include "local_session.h"

namespace ssf2t {

// The updater of the launcher, checking already, or null in a test instance: two of them run these files. An instance
// that does not parse counts as one. `make` creates it.
template <typename Make>
auto StartUpdater(const local_session::Parsed& session, const Make& make) -> decltype(make()) {
  if (session.session || !session.problem.empty()) return nullptr;
  auto updater = make();
  updater->StartCheck();
  return updater;
}

}  // namespace ssf2t

#pragma once

#include "diagnostics.h"

namespace ssf2t {

// The ReXGlue modules and guest code this program was configured with; cmake/ssf2t_runtime_identity.cmake writes it.
RuntimeIdentity ConfiguredRuntimeIdentity();

}  // namespace ssf2t

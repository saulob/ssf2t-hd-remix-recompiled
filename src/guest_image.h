#pragma once

#include <rex/kernel/recompiled_module.h>

#include "game_files.h"

namespace ssf2t {

// The recompiled code for `guest`.
rex::kernel::RecompiledModule& GuestImage(GuestVersion guest);

}  // namespace ssf2t

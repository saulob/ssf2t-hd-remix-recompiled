#include "character/akuma.h"

namespace ssf2t::character {

REXCVAR_DEFINE_BOOL(ssf2t_enable_akuma, false, "SSF2T",
                    "Enable the original HD Remix Akuma without the secret input sequence");

bool AkumaEnabled() { return REXCVAR_GET(ssf2t_enable_akuma); }

}  // namespace ssf2t::character

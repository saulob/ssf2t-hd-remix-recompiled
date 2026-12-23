#include "guest_image.h"

rex::kernel::RecompiledModule& base013_GetRecompiledModule();
#if SSF2T_TITLE_UPDATE_IMAGE
rex::kernel::RecompiledModule& tu023_GetRecompiledModule();
#endif

namespace ssf2t {

rex::kernel::RecompiledModule& GuestImage(GuestVersion guest) {
#if SSF2T_TITLE_UPDATE_IMAGE
  if (guest == GuestVersion::kTitleUpdate023) {
    return tu023_GetRecompiledModule();
  }
#endif
  return base013_GetRecompiledModule();
}

}  // namespace ssf2t

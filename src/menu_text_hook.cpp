#include "menu_text.h"

#include <rex/ppc/hook.h>

#include "title_update_image.h"

namespace {

// The string table splitter: r3 is the cursor, r4 the end of the buffer. The span up to the next LF holds whole entries.
void SplitMenuText(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  if (ctx.r4.u32 > ctx.r3.u32) {
    char* data = reinterpret_cast<char*>(base + ctx.r3.u32);
    const size_t length = ctx.r4.u32 - ctx.r3.u32;
    size_t span = 0;
    while (span < length && data[span] != '\n') ++span;
    if (span < length) ++span;
    ssf2t::PatchMainMenuExitBuffer(data, span);
    ssf2t::PatchOnlineMatchBuffer(data, span);
    ssf2t::PatchFindMatchBuffer(data, span);
    ssf2t::PatchGameLobbyHelpBuffer(data, span);
  }
  original(ctx, base);
}

}  // namespace

REX_EXTERN(__imp__base013_sub_82439830);
REX_HOOK_RAW(base013_sub_82439830) { SplitMenuText(ctx, base, __imp__base013_sub_82439830); }

#if SSF2T_TITLE_UPDATE_IMAGE
REX_EXTERN(__imp__tu023_sub_82439FA0);
REX_HOOK_RAW(tu023_sub_82439FA0) { SplitMenuText(ctx, base, __imp__tu023_sub_82439FA0); }
#endif

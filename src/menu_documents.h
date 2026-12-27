#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include <rex/ppc/hook.h>

namespace ssf2t {

// Runs TiXmlDocument::Parse(this, text, location, encoding) with `xml` in place of the guest's text. The loader frees its
// text right after parsing, so the document holds no pointer into it; the text position it returns is mapped back onto the
// guest's buffer. False when there is no guest memory for the copy and it does not fit over that text, with nothing parsed.
bool ParseGuestXml(PPCContext& ctx, uint8_t* base, PPCFunc* original, const std::string& xml);

// The guest address of `size` bytes, or 0. Tests put one that fails in its place.
using GuestAllocator = uint32_t (*)(uint32_t size);
void SetGuestXmlAllocator(GuestAllocator allocate);

// Called once, from the game's thread, when a menu flow that sells the game could not be made safe: the title must end.
void SetUnsafeMenuHandler(std::function<void()> handler);

// Parses a menu flow document without its purchase states, and past the intro when the player skips it. False when the
// text is not a flow or needs no change, with nothing parsed.
bool ParseMenuFlow(PPCContext& ctx, uint8_t* base, PPCFunc* original, const char* guest);

}  // namespace ssf2t

#include "menu_documents.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>

#include <rex/kernel/heap.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>

#include "guest_memory.h"
#include "port_settings.h"
#include "purchase_menus.h"
#include "skip_intro.h"

namespace ssf2t {
namespace {

uint8_t* GuestPtr(uint8_t* base, uint32_t address) { return const_cast<uint8_t*>(GuestHost(base, address)); }

// One line for the whole set, which the game reads together when it starts.
void LogRemoval(const char* guest) {
  static size_t removed = 0;
  if (++removed < std::size(kPurchaseFlows)) return;
  removed = 0;
  REXLOG_INFO("Purchase screens: removed from the {} menu flows guest={}", std::size(kPurchaseFlows), guest);
}

uint32_t AllocateFromGuestHeap(uint32_t size) { return REX_RUNTIME()->GetGuestHeap().SystemHeapAlloc(size); }
GuestAllocator g_allocate = AllocateFromGuestHeap;

std::mutex g_handler_mutex;
std::function<void()> g_unsafe_menu;

void ReportUnsafeMenu(const std::string& flow, const char* reason, const char* guest) {
  REXLOG_ERROR("Purchase screens: {} is not safe to run, {} guest={}", flow, reason, guest);
  std::function<void()> handler;
  {
    const std::lock_guard lock(g_handler_mutex);
    handler = std::exchange(g_unsafe_menu, {});
  }
  if (handler) handler();
}

}  // namespace

void SetGuestXmlAllocator(GuestAllocator allocate) { g_allocate = allocate ? allocate : AllocateFromGuestHeap; }

void SetUnsafeMenuHandler(std::function<void()> handler) {
  const std::lock_guard lock(g_handler_mutex);
  g_unsafe_menu = std::move(handler);
}

bool ParseGuestXml(PPCContext& ctx, uint8_t* base, PPCFunc* original, const std::string& xml) {
  const uint32_t text = ctx.r4.u32;
  const uint32_t original_size = uint32_t(std::strlen(reinterpret_cast<const char*>(GuestPtr(base, text))));
  const uint32_t size = uint32_t(xml.size() + 1);
  const uint32_t owned = g_allocate(size);
  if (!owned && size > original_size + 1) return false;
  const uint32_t copy = owned ? owned : text;
  std::memcpy(GuestPtr(base, copy), xml.c_str(), size);
  ctx.r4.u64 = copy;
  original(ctx, base);
  const uint32_t end = ctx.r3.u32;
  if (end >= copy && end < copy + size) {
    const uint32_t left = std::min<uint32_t>(copy + size - 1 - end, original_size);
    ctx.r3.u64 = text + original_size - left;
  }
  if (owned) REX_RUNTIME()->GetGuestHeap().SystemHeapFree(copy);
  return true;
}

bool ParseMenuFlow(PPCContext& ctx, uint8_t* base, PPCFunc* original, const char* guest) {
  const uint32_t text = ctx.r4.u32;
  if (!text) return false;
  const char* flow = reinterpret_cast<const char*>(GuestPtr(base, text));
  const void* end = std::memchr(flow, '\0', kMenuFlowHead);
  const size_t head = end ? size_t(static_cast<const char*>(end) - flow) : kMenuFlowHead;
  const std::string name(MenuFlowName(std::string_view(flow, head)));
  if (name.empty()) return false;

  std::string xml = flow;
  const PurchaseRemoval purchase = RemovePurchaseStates(xml);
  const bool sold = purchase == PurchaseRemoval::kRemoved || purchase == PurchaseRemoval::kCutOff;
  bool changed = sold;
  if (Settings().skip_intro.Get()) {
    if (std::optional<std::string> patched = PatchGameflowIntro(xml)) {
      xml = std::move(*patched);
      changed = true;
    }
  }
  const bool parsed = changed && ParseGuestXml(ctx, base, original, xml);
  if (purchase == PurchaseRemoval::kUnsafeLayout) {
    ReportUnsafeMenu(name, "unknown layout", guest);
  } else if (sold && !parsed) {
    ReportUnsafeMenu(name, "out of guest memory", guest);
  } else if (purchase == PurchaseRemoval::kCutOff) {
    REXLOG_WARN("Purchase screens: cut off from {}, which has another layout guest={}", name, guest);
  } else if (purchase == PurchaseRemoval::kRemoved) {
    LogRemoval(guest);
  }
  return parsed;
}

}  // namespace ssf2t

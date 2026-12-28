#pragma once

#include <cstddef>
#include <mutex>
#include <utility>
#include <vector>

#include <rex/kernel/object/object_table.h>

namespace ssf2t::test {

// The guest handles a test opened, each closed once. A creation that failed gave no handle, so there is none to close.
class OwnedHandles {
 public:
  using Handle = rex::kernel::X_HANDLE;

  explicit OwnedHandles(rex::kernel::IObjectTable& table) : table_(table) {}
  ~OwnedHandles() { CloseAll(); }
  OwnedHandles(const OwnedHandles&) = delete;
  OwnedHandles& operator=(const OwnedHandles&) = delete;

  Handle Add(Handle handle) {
    std::lock_guard lock(mutex_);
    if (handle) handles_.push_back(handle);
    return handle;
  }

  size_t Count() const {
    std::lock_guard lock(mutex_);
    return handles_.size();
  }

  // Returns how many the table refused.
  size_t CloseAll() {
    std::vector<Handle> taken;
    {
      std::lock_guard lock(mutex_);
      taken = std::exchange(handles_, {});
    }
    size_t refused = 0;
    for (const Handle handle : taken) refused += !table_.Close(handle);
    return refused;
  }

 private:
  rex::kernel::IObjectTable& table_;
  mutable std::mutex mutex_;
  std::vector<Handle> handles_;
};

}  // namespace ssf2t::test

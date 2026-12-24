#pragma once

#include <cstddef>
#include <cstdint>

#include "character/evil_ryu_moves.h"
#include "character/ultra_navigation.h"

namespace ssf2t::character {

// The port-side state the Character Select and the Ultra fighters' moves keep outside the guest, laid out for the
// rollback blob: the Ultra cell mask, then both sides' move trackers.
inline constexpr size_t kHostRollbackBytes = 1 + HostMoves::kBytes;

inline void SaveHostRollback(const UltraNavigation& ultra, const HostMoves& moves, uint8_t* out) {
  *out++ = ultra.Mask();
  moves.Save(out);
}

inline void LoadHostRollback(UltraNavigation& ultra, HostMoves& moves, const uint8_t* in) {
  ultra.Restore(*in++);
  moves.Load(in);
}

// A new online Character Select starts from nothing on both peers.
inline void ResetHostSelect(UltraNavigation& ultra, HostMoves& moves) {
  ultra.Reset();
  moves.Reset();
}

// Hands the codec to the netplay layer; the static in host_rollback.cpp does it once at startup.
void InstallHostRollback();
void ResetOnlineSelectState();

}  // namespace ssf2t::character

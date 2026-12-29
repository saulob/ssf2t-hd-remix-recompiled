#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "child_process.h"

namespace ssf2t::test {

inline constexpr char kMovesRestored[] = "a loaded frame gives back each extra fighter's move";
inline constexpr char kPortRestored[] = "a loaded frame gives back all the port keeps of the fighters";

// What the session that takes frames back left behind, beside the one that plays them once.
struct RollbackEvidence {
  ChildResult result;
  bool ended = false;  // the trace closes, so nothing is missing from it
  int expected_frames = 0;
  int frames = 0;
  int loads = 0;
  int evil_moves_lost = 0;
  int violent_moves_lost = 0;
  std::vector<std::string> failed;
};

// Why the session proves nothing, or an empty text. With the defect both extra fighters must be seen losing a move;
// a crash, a hang or a missing frame never counts as seeing it.
inline std::string RejectRollbackEvidence(const RollbackEvidence& evidence, bool defect) {
  if (!evidence.result.Exited(0)) return "the session did not exit cleanly: " + evidence.result.Describe();
  if (!evidence.ended) return "the trace is cut off";
  if (evidence.expected_frames <= 0) return "the reference session played nothing";
  if (evidence.frames != evidence.expected_frames) {
    return std::to_string(evidence.frames) + " frames, wanted " + std::to_string(evidence.expected_frames);
  }
  if (evidence.loads <= 0) return "no frame was taken back";
  for (const std::string& what : evidence.failed) {
    const bool wanted = defect && (std::string_view(what) == kMovesRestored || std::string_view(what) == kPortRestored);
    if (!wanted) return "another check failed: " + what;
  }
  const int lost = evidence.evil_moves_lost + evidence.violent_moves_lost;
  if (!defect) return lost == 0 && evidence.failed.empty() ? "" : "a move was lost without the defect";
  if (evidence.evil_moves_lost <= 0) return "no move of Evil Ryu was lost";
  if (evidence.violent_moves_lost <= 0) return "no move of Violent Ken was lost";
  for (const std::string& what : evidence.failed) {
    if (what == kMovesRestored) return "";
  }
  return "the lost moves were not reported";
}

}  // namespace ssf2t::test

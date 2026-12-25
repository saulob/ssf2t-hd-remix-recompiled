// The scripted service with the Worker's rules for crash dumps, in memory.
#pragma once

#include <algorithm>

#include "report_service.h"
#include "synthetic_dump.h"

namespace report_test {

inline constexpr char kFiled[] = "SSF2-DDDDDD";

struct DumpShelf {
  // Set before use.
  bool takes_dumps = true;
  bool refuses = false;          // the report is taken, its dump is not
  int lost_after = -1;           // parts until one connection is lost
  bool end_unanswered = false;   // one dump_end is carried out and its answer lost
  bool always_incomplete = false;

  std::string bytes;
  std::string file;
  int64_t expected = 0;
  bool complete = false;
  size_t received = 0;  // over every connection
  std::atomic<int> parts{0};

  void Open(Service& service) {
    service.On("hello", [this](const json::Value&) {
      return std::string(",\"capabilities\":{\"protocol_version\":3,\"bug_reports\":true") + (takes_dumps ? ",\"crash_dumps\":true}" : "}");
    });
    service.On("incident.file", [this](const json::Value& frame) {
      std::string answer = std::string(",\"ticket\":\"") + kFiled + "\",\"receipt\":\"" + kReceipt + "\",\"submitted_at\":5000";
      if (!frame.Find("dump_bytes")) return answer;
      if (refuses) return answer + ",\"dump\":\"refused\"";
      file = frame.Find("dump_file")->AsString();
      expected = frame.Find("dump_bytes")->AsInt64().value_or(0);
      return answer + ",\"dump\":\"expected\"";
    });
    service.On("incident.dump", [this](const json::Value& frame) {
      if (!Owned(frame)) return std::string("!not_found");
      return ",\"stored\":" + std::to_string(bytes.size()) + ",\"bytes\":" + std::to_string(expected) + ",\"complete\":" + (complete ? "true" : "false");
    });
    service.On("incident.dump_end", [this](const json::Value& frame) {
      if (!Owned(frame)) return std::string("!not_found");
      if (always_incomplete || int64_t(bytes.size()) != expected) return std::string("!dump_incomplete");
      complete = true;
      return std::string(std::exchange(end_unanswered, false) ? "?" : "");
    });
    service.OnBytes([this](const std::vector<uint8_t>& frame) {
      if (lost_after == 0) {
        lost_after = -1;
        return false;
      }
      if (lost_after > 0) --lost_after;
      if (frame.size() <= 4 || frame[0] != 0x44 || frame[1] != 0x49 || frame[2] != 1 || frame[3] != 1) return false;
      bytes.append(frame.begin() + 4, frame.end());
      received += frame.size() - 4;
      ++parts;
      return int64_t(bytes.size()) <= expected;
    });
  }

 private:
  bool Owned(const json::Value& frame) const {
    return expected > 0 && frame.Find("ticket")->AsString() == kFiled && frame.Find("receipt")->AsString() == kReceipt;
  }
};

}  // namespace report_test

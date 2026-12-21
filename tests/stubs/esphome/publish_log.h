#pragma once

// Shared publish log for the entity test doubles: every stub publish_state
// appends here so plain-C++ tests can assert cross-entity publish ordering.

#include <string>
#include <vector>

namespace esphome {

inline std::vector<std::string>& publish_log() {
  static std::vector<std::string> log;
  return log;
}

}  // namespace esphome

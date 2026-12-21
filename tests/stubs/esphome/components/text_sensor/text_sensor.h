#pragma once

// Test double for esphome::text_sensor::TextSensor: records every published
// state, and appends to the shared log so tests can assert cross-entity publish
// ordering. Only seen by plain-C++ test builds (-Itests/stubs comes first).

#include <string>
#include <vector>

#include "esphome/publish_log.h"

namespace esphome::text_sensor {

class TextSensor {
 public:
  void publish_state(const std::string& state) {
    this->states.push_back(state);
    esphome::publish_log().push_back("text:" + state);
  }

  std::vector<std::string> states;
};

}  // namespace esphome::text_sensor

#pragma once

// Test double for esphome::sensor::Sensor: records every published state, and
// appends to the shared publish log for cross-entity ordering assertions.

#include <cstdio>
#include <vector>

#include "esphome/publish_log.h"

namespace esphome::sensor {

class Sensor {
 public:
  void publish_state(float state) {
    this->states.push_back(state);
    char tag[32];
    std::snprintf(tag, sizeof(tag), "sensor:%g", (double)state);
    esphome::publish_log().push_back(tag);
  }

  std::vector<float> states;
};

}  // namespace esphome::sensor

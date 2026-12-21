#pragma once

// Test double for esphome::binary_sensor::BinarySensor: records every published
// state, and appends to the shared publish log for ordering assertions.

#include <vector>

#include "esphome/publish_log.h"

namespace esphome::binary_sensor {

class BinarySensor {
 public:
  void publish_state(bool state) {
    this->states.push_back(state);
    esphome::publish_log().push_back(state ? "binary:1" : "binary:0");
  }

  std::vector<bool> states;
};

}  // namespace esphome::binary_sensor

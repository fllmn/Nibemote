#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esphome/core/hal.h"  // IRAM_ATTR (the ISR shares these wire facts)
#include "nibe_protocol.h"

namespace esphome::nibe {

/// Boundary tokens shared by the ISR tracker and the task parser — one
/// spelling, so the two cannot drift. IRAM_ATTR: both callers on the ISR side
/// need these in DRAM code (OTA writes disable the flash cache).
static inline IRAM_ATTR bool is_poll_hi(uint8_t byte) {
  return byte == 0x00 || byte == 0x41;
}
static inline IRAM_ATTR bool is_ctrl_byte(uint8_t byte) {
  return byte == CTRL_ACK || byte == CTRL_ENQ || byte == CTRL_NAK ||
         byte == CTRL_ETX;
}

}  // namespace esphome::nibe

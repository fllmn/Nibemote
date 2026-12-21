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

/// Acquire/release loads and stores for the SPSC rings the ISR shares with the
/// task — one spelling, so the rings cannot drift apart.
static inline IRAM_ATTR uint32_t q_load_(volatile uint32_t* ptr) {
  return __atomic_load_n(ptr, __ATOMIC_ACQUIRE);
}
static inline IRAM_ATTR void q_store_(volatile uint32_t* ptr, uint32_t value) {
  __atomic_store_n(ptr, value, __ATOMIC_RELEASE);
}

}  // namespace esphome::nibe

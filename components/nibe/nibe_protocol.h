#pragma once

#include <stddef.h>
#include <stdint.h>

// Wire facts only — no ESPHome headers, so the pure decode/encode helpers and
// their plain-C++ tests can include this (nibe_frame.h adds the IRAM predicates
// on top).

namespace esphome::nibe {

// --- Wire constants (facts: docs/protocol.md, docs/commands.md) ---

static constexpr uint8_t CTRL_ACK =
    0x06;  // polled node: nothing to send / master grant
static constexpr uint8_t CTRL_ENQ = 0x05;  // polled node: I have a frame
static constexpr uint8_t CTRL_NAK = 0x15;
static constexpr uint8_t CTRL_ETX =
    0x03;  // exchange close, sent by the frame's sender

static constexpr uint16_t ADDR_VVM300 = 0x000A;     // bus master
static constexpr uint16_t ADDR_PANEL = 0x00F9;      // default display panel
static constexpr uint16_t ADDR_ROOM_UNIT = 0x00FA;  // Nibe RE 10 room unit
static constexpr uint16_t ADDR_RELAY = 0x00F5;
static constexpr uint16_t ADDR_ACCESSORY = 0x00F1;
static constexpr uint16_t ADDR_HEAT_PUMP = 0x41C9;  // heat pump slot; address and
// cmd 0x65/0x71 layouts observed on an F2025 — other F20xx units unverified
// (docs/hypotheses.md, cross-unit verification)

// panel -> master frames, cmd 0x40, data [b0, b1, 00, 00] (commands.md)
static constexpr uint8_t CMD_KEY = 0x40;
static constexpr uint8_t KEY_PLUS = 0x01;
static constexpr uint8_t KEY_MINUS = 0x02;
// knob event: id 0x03 (owner recall, unverified), data[1] = placement u8
// (hypotheses.md)
static constexpr uint8_t KEY_KNOB = 0x03;
static constexpr uint8_t KEY_ENTER = 0x04;

// display announce/heartbeat frame: cmd 0x40, data 40 88 00 00 (commands.md)
static constexpr uint8_t CMD_ANNOUNCE = 0x40;

// master->display rows, sender 0x000A: 0x50 symbol strip, 0x51..0x53 rows 2..4
// latin-1 (commands.md)
static constexpr uint8_t CMD_ROW_BASE = 0x50;

static constexpr uint8_t CMD_MENU_REQ = 0x22;  // master boot ping (empty frame)
static constexpr uint8_t CMD_MENU2 =
    0x62;  // master menu request; reply data [0x0F]
static constexpr uint8_t CMD_KEEPALIVE = 0xFF;  // empty keepalive frame

// clock query (~64 s): the panel answers yy mm dd hh mm ss + day-of-week
// (protocol.md "The clock")
static constexpr uint8_t CMD_CLOCK = 0xD4;

// F20xx sensor block: empty push, 19-byte answer (9 LE s16 words + pad) — word
// map: commands.md
static constexpr uint8_t CMD_SENSOR = 0x65;

// F20xx status block: len-0 push, 16-byte answer, byte-packed (offset map:
// commands.md)
static constexpr uint8_t CMD_STATUS = 0x71;

// 0xC0: forum parameter map from a different product line — kept as a rejected
// citation (hypotheses.md)
static constexpr uint8_t CMD_PARAM = 0xC0;

// register scheme: read 0x72 `05 <reg>` (write 0x76 `05 <reg> <val>` — reads
// only, commands.md)
static constexpr uint8_t CMD_REG_READ = 0x72;
static constexpr uint8_t REG_PREFIX = 0x05;

// one-shot menu/state query, seen master->panel only; the panel can send it as
// an experiment
static constexpr uint8_t CMD_STATE_QUERY = 0x32;
// master one-shot notification (empty payload); the RE 10 temp probe answers
// these in-window
static constexpr uint8_t CMD_ONE_SHOT_33 = 0x33;

// XOR-8 over cmd, sender, len and data. Pure/ISR-safe.
static inline uint8_t checksum8(const uint8_t* data, size_t length) {
  uint8_t xor_sum = 0;
  for (size_t byte_index = 0; byte_index < length; byte_index++) {
    xor_sum ^= data[byte_index];
  }
  return xor_sum;
}

static constexpr size_t FRAME_MAX_DATA =
    64;  // data cap we buffer for events/arena

/// Build a frame into output; returns the frame length incl. checksum — ETX is
/// not appended (protocol.md: sender closes)
static inline size_t build_frame(uint8_t* output, size_t output_capacity,
                                 uint8_t cmd, uint16_t sender,
                                 const uint8_t* data, size_t data_len) {
  size_t frame_length = 4 + data_len + 1;
  if (output == nullptr || output_capacity < frame_length || data_len > 255) {
    return 0;
  }
  output[0] = cmd;
  output[1] = static_cast<uint8_t>(sender >> 8);
  output[2] = static_cast<uint8_t>(sender & 0xFF);
  output[3] = static_cast<uint8_t>(data_len);
  for (size_t byte_index = 0; byte_index < data_len; byte_index++) {
    output[4 + byte_index] = data[byte_index];
  }
  output[4 + data_len] = checksum8(output, 4 + data_len);
  return frame_length;
}

}  // namespace esphome::nibe

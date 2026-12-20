#include "nibe_codec.h"

#include <stdio.h>

namespace esphome::nibe {

namespace {
uint16_t le16_(const uint8_t* p) {
  return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
uint8_t bcd_encode_(uint8_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }
}  // namespace

// Row-1 symbol strip: the panel's annunciators (docs/commands.md). The
// `confirmed` flag records panel-observed confidence; the unmapped bits stay
// visible for the web experiment table.
const SymbolBit SYMBOL_BITS[] = {
    {0, 7, SYM_COMPRESSOR_RUNNING, "compressor running", "compressor_running",
     true},
    {0, 6, SYM_FAN_A, "fan speed A", "fan_speed_a", true},
    {0, 5, SYM_FAN_B, "fan speed B", "fan_speed_b", true},
    {0, 4, SYM_NONE, "?", "", false},
    {0, 3, SYM_NONE, "?", "", false},
    {0, 2, SYM_NONE, "?", "", false},
    {0, 1, SYM_NONE, "?", "", false},
    {0, 0, SYM_NONE, "?", "", false},
    {1, 7, SYM_HOT_WATER, "extra hot water", "hot_water", true},
    {1, 6, SYM_HOT_WATER_A, "hw A (3h)", "hot_water_a", true},
    {1, 5, SYM_HOT_WATER_B, "hw B (periodic)", "hot_water_b", false},
    {1, 4, SYM_NONE, "?", "", false},
    {1, 3, SYM_NONE, "?", "", false},
    {1, 2, SYM_NONE, "?", "", false},
    {1, 1, SYM_NONE, "?", "", false},
    {1, 0, SYM_NONE, "?", "", false},
    {2, 7, SYM_PUMP, "pump", "pump", true},
    {2, 6, SYM_NONE, "?", "", false},
    {2, 5, SYM_NONE, "?", "", false},
    {2, 4, SYM_NONE, "?", "", false},
    {2, 3, SYM_HEATING, "heating system", "heating", true},
    {2, 2, SYM_NONE, "?", "", false},
    {2, 1, SYM_NONE, "? (addition heater?)", "", false},
    {2, 0, SYM_DEFROST, "defrost", "defrost", true},
};
const size_t SYMBOL_BIT_COUNT = sizeof(SYMBOL_BITS) / sizeof(SYMBOL_BITS[0]);

uint32_t decode_symbol_bits(const uint8_t* data, size_t len) {
  uint32_t flags = 0;
  if (data == nullptr) return flags;
  for (size_t i = 0; i < SYMBOL_BIT_COUNT; i++) {
    const SymbolBit& b = SYMBOL_BITS[i];
    if (b.flag == SYM_NONE || b.byte >= len) continue;
    if ((data[b.byte] >> b.bit) & 1u) flags |= symbol_mask(b.flag);
  }
  return flags;
}

void describe_symbol_state(uint32_t flags, char* out, size_t len) {
  if (out == nullptr || len == 0) return;
  const bool running = (flags & symbol_mask(SYM_COMPRESSOR_RUNNING)) != 0;
  const bool fan_a = (flags & symbol_mask(SYM_FAN_A)) != 0;
  const bool fan_b = (flags & symbol_mask(SYM_FAN_B)) != 0;
  const char* fan = fan_a && fan_b
                        ? "fan A+B"
                        : (fan_a ? "fan A" : (fan_b ? "fan B" : nullptr));
  if (fan != nullptr)
    snprintf(out, len, "%s / %s", running ? "running" : "off", fan);
  else
    snprintf(out, len, "%s", running ? "running" : "off");
}

bool f2025_word(const FrameView& f, uint8_t index, int16_t* raw) {
  size_t off = (size_t)index * 2;
  if (raw == nullptr || f.data == nullptr || off + 2 > f.len) return false;
  *raw = (int16_t)le16_(&f.data[off]);
  return true;
}

float celsius_from_tenths(int16_t raw) { return (float)raw / 10.0f; }

bool f2025_register(const FrameView& f, uint8_t offset, bool is_signed,
                    float scale, float* value) {
  if (value == nullptr || f.data == nullptr || (size_t)offset + 2 > f.len)
    return false;
  uint16_t raw = le16_(&f.data[offset]);
  *value = (is_signed ? (float)(int16_t)raw : (float)raw) * scale;
  return true;
}

bool parse_register_request(const FrameView& f, uint8_t* reg) {
  if (reg == nullptr || f.data == nullptr || f.cmd != CMD_REG_READ ||
      f.len != 2 || f.data[0] != REG_PREFIX)
    return false;
  *reg = f.data[1];
  return true;
}

bool is_register_answer(const FrameView& f, uint16_t expected_addr) {
  return f.cmd == CMD_REG_READ && f.sender == expected_addr;
}

uint8_t d4_tail_byte(uint8_t configured, uint8_t day_of_week) {
  return configured != 0 ? configured : day_of_week;
}

// The real display's register block, captured from ../nibemote/captures:
// constant across every capture, 128 bytes for registers 0x40..0xBF. The master
// sweeps it at startup.
static constexpr uint8_t PANEL_REGS[128] = {
    0x06, 0x00, 0x00, 0x00, 0x68, 0x77, 0xD7, 0x00, 0x01, 0x00, 0x00, 0x00,
    0x06, 0x00, 0x00, 0x00, 0x68, 0x77, 0xD7, 0x00, 0x01, 0x00, 0x00, 0x00,
    0x13, 0x00, 0x00, 0x00, 0x66, 0x77, 0xD7, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0xD1, 0xD0, 0xE0, 0x4B,
};

bool panel_register_value(uint8_t reg, uint8_t* value) {
  if (value == nullptr || reg < 0x40 || reg > 0xBF) return false;
  *value = PANEL_REGS[reg - 0x40];
  return true;
}

size_t parse_hex_bytes(const char* s, uint8_t* out, size_t cap) {
  if (s == nullptr || out == nullptr) return 0;
  size_t n = 0;
  int hi = -1;
  for (; *s != 0; s++) {
    const char c = *s;
    int v;
    if (c >= '0' && c <= '9')
      v = c - '0';
    else if (c >= 'a' && c <= 'f')
      v = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F')
      v = c - 'A' + 10;
    else if (c == ' ')
      continue;
    else
      return 0;  // not hex
    if (hi < 0) {
      hi = v;
    } else {
      if (n >= cap) return 0;  // would overflow the caller's buffer
      out[n++] = (uint8_t)((hi << 4) | v);
      hi = -1;
    }
  }
  return hi < 0 ? n : 0;  // an odd digit count is not a byte string
}

bool append_checksum(uint8_t* frame, size_t len, size_t cap, size_t* out_len) {
  if (frame == nullptr || out_len == nullptr || len == 0 || len + 1 > cap)
    return false;
  frame[len] = checksum8(frame, len);
  *out_len = len + 1;
  return true;
}

void encode_d4_clock(uint16_t year, uint8_t month, uint8_t day, uint8_t hour,
                     uint8_t minute, uint8_t second, uint8_t tail,
                     uint8_t out[7]) {
  out[0] = bcd_encode_((uint8_t)(year % 100));
  out[1] = bcd_encode_(month);
  out[2] = bcd_encode_(day);
  out[3] = bcd_encode_(hour);
  out[4] = bcd_encode_(minute);
  out[5] = bcd_encode_(second);
  out[6] = tail;
}

}  // namespace esphome::nibe

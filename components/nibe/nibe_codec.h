#pragma once

#include <stddef.h>
#include <stdint.h>

#include <string>

#include "nibe_protocol.h"

// Decode and encode helpers over a frame view — no ESPHome, so they unit-test
// with plain C++.

namespace esphome::nibe {

/// The parts of a frame a decoder needs: no timestamp, no transport, no
/// entities.
struct FrameView {
  uint8_t cmd;
  uint16_t sender;
  const uint8_t* data;
  uint8_t len;
};

/// Decode a NUL-padded Latin-1 display row to the UTF-8 bytes used by
/// ScreenState and entities. Conversion stops at the first NUL; a null input
/// produces an empty string.
std::string latin1_to_utf8(const uint8_t* data, size_t length);

/// Row-1 symbol-strip annunciators (cmd 0x50). These are the panel's
/// indicators, not a plant model.
enum SymbolFlag : uint8_t {
  SYM_COMPRESSOR_RUNNING = 0,  // b0.7: compressor running
  SYM_FAN_A,                   // b0.6: outdoor fan speed A
  SYM_FAN_B,                   // b0.5: outdoor fan speed B
  SYM_HOT_WATER,               // b1.7: extra hot water
  SYM_HOT_WATER_A,             // b1.6: hot water A (3 h)
  SYM_HOT_WATER_B,             // b1.5: hot water B (periodic), heuristic
  SYM_PUMP,                    // b2.7: circulation pump
  SYM_HEATING,                 // b2.3: heating system
  SYM_DEFROST,                 // b2.0: defrost
  SYM_COUNT,
  SYM_NONE = 0xFF,
};

inline uint32_t symbol_mask(SymbolFlag flag) {
  return 1UL << static_cast<uint8_t>(flag);
}

/// One row-1 bit and the flag it maps to. `SYM_NONE` keeps experimental bits
/// visible to the web table.
struct SymbolBit {
  uint8_t byte;
  uint8_t bit;
  SymbolFlag flag;
  const char* label;
  const char* json;
  bool confirmed;
};

extern const SymbolBit SYMBOL_BITS[];
extern const size_t SYMBOL_BIT_COUNT;

/// Decode a row-1 strip (up to 3 bytes) into a bitmask of `SymbolFlag`.
uint32_t decode_symbol_bits(const uint8_t* data, size_t length);
/// Compact state from the flags: "off", "running", "running / fan A", "off /
/// fan B", ...
void describe_symbol_state(uint32_t flags, char* output, size_t length);

/// F20xx sensor block (cmd 0x65): word `index` as a signed LE 16-bit value.
bool f20xx_word(const FrameView& frame, uint8_t index, int16_t* raw);
/// F20xx sensor words are tenths of a degree.
float celsius_from_tenths(int16_t raw);
/// Generic answer field: u16/s16 LE at `offset`, scaled. False when the frame
/// is too short.
bool f20xx_register(const FrameView& frame, uint8_t offset, bool is_signed,
                    float scale, float* value);

/// RE 10 empirical LOWER-BRANCH inverse (docs/re10-temperature-encoding.md):
/// rounded linear interpolation of a dense capture-derived lookup table, not an
/// exact firmware transfer law. Input is tenths of a degree; the observed
/// numeric range is -79.0..88.7 C. False outside that range or for a null
/// output; input is never clamped. Duplicate temperatures return the lowest
/// count.
bool re10_count_from_tenths(int16_t celsius_tenths, uint16_t* count);
/// Build `[id, relay, count_hi, count_lo]` for either RE 10 report path. False
/// when the temperature is outside the empirical range or `output` is null;
/// `output` is written only on success.
bool re10_encode_report(int16_t celsius_tenths, uint8_t id, uint8_t relay,
                        uint8_t output[4]);

/// 0x72 request payload `05 <reg>`; false when the frame is not a register
/// request.
bool parse_register_request(const FrameView& frame, uint8_t* register_number);
/// A 0x72 frame from the node the request was addressed to: its answer (payload
/// grammar still open).
bool is_register_answer(const FrameView& frame, uint16_t expected_address);

/// Passive 0x72 pairing: the answer belongs to the register the master last
/// asked the polled node about, and only until the master moves to another node
/// (the node answers in its next turn).
class RegisterPairing {
 public:
  void request(uint8_t register_number, uint16_t node_address) {
    this->register_number_ = register_number;
    this->node_address_ = node_address;
    this->pairing_valid_ = true;
  }
  void clear() { this->pairing_valid_ = false; }
  /// A poll opens an exchange; a poll to another node closes the pending
  /// pairing.
  void poll(uint16_t node_address) {
    if (node_address != this->node_address_) {
      this->pairing_valid_ = false;
    }
  }
  /// True (and yields the register) when this frame is that node's answer.
  bool answer(const FrameView& frame, uint8_t* register_number) const {
    if (!this->pairing_valid_ ||
        !is_register_answer(frame, this->node_address_)) {
      return false;
    }
    if (register_number != nullptr) {
      *register_number = this->register_number_;
    }
    return true;
  }

 private:
  uint8_t register_number_{0};
  uint16_t node_address_{0};
  bool pairing_valid_{false};
};

/// D4 tail byte: the configured override, else the day of week (0 = auto).
uint8_t d4_tail_byte(uint8_t configured, uint8_t day_of_week);
/// The panel's register block (0x40..0xBF) as captured from the real display;
/// false outside it.
bool panel_register_value(uint8_t register_number, uint8_t* value);
/// Parse space-separated hex pairs ("72 05 11" or "720511") into bytes; 0 on
/// odd/invalid/overflow.
size_t parse_hex_bytes(const char* text, uint8_t* output, size_t capacity);
/// Append the XOR-8 checksum to a frame built without one; false when it would
/// not fit.
bool append_checksum(uint8_t* frame, size_t length, size_t capacity,
                     size_t* output_length);
/// D4 answer payload: yy mm dd hh mm ss + tail (day-of-week, Sunday=1).
void encode_d4_clock(uint16_t year, uint8_t month, uint8_t day, uint8_t hour,
                     uint8_t minute, uint8_t second, uint8_t tail,
                     uint8_t output[7]);

}  // namespace esphome::nibe

#pragma once

#include <stddef.h>
#include <stdint.h>

#include <utility>
#include <vector>

#include "nibe_codec.h"
#include "nibe_observer.h"
#include "nibe_screen.h"

#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif

namespace esphome::nibe {

/// Generic F20xx answer register: u16/s16 LE at byte `offset` of cmd's answer,
/// times `scale` (docs/commands.md).
struct F20xxRegSpec {
  uint8_t cmd;
  uint8_t offset;
  float scale;
  bool is_signed;
};

/// The loop-summary values the counter entities publish. The caller samples
/// the volatile counters once into this snapshot so a summary period publishes
/// one consistent set of values.
struct SummarySnapshot {
  uint32_t frames_ok{0};
  uint32_t frames_bad{0};
  uint32_t polls_own{0};
  uint32_t polls_other{0};
  uint32_t tx_sent{0};
  uint32_t anomalies{0};
  uint32_t echo_filtered{0};
  uint32_t wire_overflow{0};
  uint32_t parity_errors{0};
  uint32_t framing_errors{0};
  float gap_seconds{0};
};

/// The entity-sink adapter: owns every entity sink list and the publish
/// ordering. The hub decodes and observes; this module routes the results to
/// the attached entities from one place, so ordering is structure rather than
/// a comment kept at the call site. Task context only — no transport, no
/// parser, no logging (plain-C++ testable with the stubs under tests/stubs).
class EntityPublisher {
 public:
#ifdef USE_TEXT_SENSOR
  void attach_row_sensor(uint8_t row, text_sensor::TextSensor* sink) {
    this->row_sinks_.push_back({row, sink});
  }
  void attach_key_name(text_sensor::TextSensor* sink) {
    this->key_name_sink_ = sink;
  }
  /// Decoded row-1 state ("running / fan A", "off", ...) from
  /// nibe_codec::describe_symbol_state.
  void attach_compressor_state(text_sensor::TextSensor* sink) {
    this->compressor_state_sink_ = sink;
  }
  /// Raw 16-bit sensor-block word as hex ("0x3400") — for non-thermal words
  /// that /10-°C rendering cannot carry.
  void attach_f20xx_word_hex(uint8_t word_index,
                             text_sensor::TextSensor* sink) {
    this->f20xx_word_hex_sinks_.push_back({word_index, sink});
  }
  /// Raw data bytes (hex) of the F20xx's answer to cmd N — delivered to the
  /// decoding watch.
  void attach_f20xx_frame_hex(uint8_t cmd, text_sensor::TextSensor* sink) {
    this->f20xx_frame_hex_sinks_.push_back({cmd, sink});
  }
#endif
#ifdef USE_SENSOR
  void attach_counter(uint8_t counter_index, sensor::Sensor* sink) {
    this->counter_sinks_.push_back({counter_index, sink});
  }
  void attach_f20xx_register(uint8_t cmd, uint8_t offset, float scale,
                             bool is_signed, sensor::Sensor* sink) {
    this->f20xx_reg_sinks_.push_back(
        {F20xxRegSpec{cmd, offset, scale, is_signed}, sink});
  }
  void attach_gap_sensor(sensor::Sensor* sink) { this->gap_sink_ = sink; }
#endif
#ifdef USE_BINARY_SENSOR
  void attach_polled(binary_sensor::BinarySensor* sink) {
    this->polled_sink_ = sink;
  }
  /// A decoded row-1 annunciator: `mask` selects the SymbolFlag bit(s) this
  /// entity publishes.
  void attach_symbol(binary_sensor::BinarySensor* sink, uint32_t mask) {
    this->symbol_sinks_.push_back({mask, sink});
  }
#endif

  /// A master row frame in our slot, after the hub updated the ScreenState.
  /// Rows 2..4 publish their text to the matching row sinks; row 1 (the symbol
  /// strip) publishes the decoded flags to the symbol sinks, the compact state
  /// text, and the raw strip hex to the row-1 sinks — in that order.
  void publish_screen_row(uint8_t row, const ScreenState& screen,
                          const char* row1_hex);

  /// A foreign-node observation: F20xx sensor words as hex, then the generic
  /// answer registers, then the raw answer hex for the decoding watch.
  void publish_observation(const FrameView& view,
                           const BusObservation& observation,
                           const char* payload_hex);

  /// A key frame from our own address: the key-name entity.
  void publish_key_name(uint8_t key);
  /// The key-name table itself (the hub logs the name; one copy lives here).
  const char* key_name(uint8_t key) const;

  /// The periodic summary: counter entities by index, then the gap sensor.
  void publish_summary(const SummarySnapshot& summary);
  /// Every loop pass: whether the master still polls our slot.
  void publish_polled(bool fresh);

 private:
#ifdef USE_TEXT_SENSOR
  struct RowSink {
    uint8_t row;
    text_sensor::TextSensor* sensor;
  };
  std::vector<RowSink> row_sinks_;
  text_sensor::TextSensor* key_name_sink_{nullptr};
  text_sensor::TextSensor* compressor_state_sink_{nullptr};
  std::vector<std::pair<uint8_t, text_sensor::TextSensor*>>
      f20xx_word_hex_sinks_{};
  std::vector<std::pair<uint8_t, text_sensor::TextSensor*>>
      f20xx_frame_hex_sinks_{};
#endif
#ifdef USE_SENSOR
  std::vector<std::pair<uint8_t, sensor::Sensor*>> counter_sinks_;
  std::vector<std::pair<F20xxRegSpec, sensor::Sensor*>> f20xx_reg_sinks_{};
  sensor::Sensor* gap_sink_{nullptr};
#endif
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor* polled_sink_{nullptr};
  struct SymbolSink {
    uint32_t mask;
    binary_sensor::BinarySensor* sensor;
  };
  std::vector<SymbolSink> symbol_sinks_;
#endif
};

}  // namespace esphome::nibe

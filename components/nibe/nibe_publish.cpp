#include "nibe_publish.h"

#include <cstdio>

namespace esphome::nibe {

// Key names for the cmd-0x40 key ids (commands.md). One copy, owned by the
// adapter that publishes them.
static const char* const KEY_NAMES[] = {"?", "PLUS", "MINUS", "?", "ENTER"};
static constexpr size_t KEY_NAMES_N = sizeof(KEY_NAMES) / sizeof(KEY_NAMES[0]);

void EntityPublisher::publish_screen_row(uint8_t row, const ScreenState& screen,
                                         const char* row1_hex) {
  if (row >= 2) {
#ifdef USE_TEXT_SENSOR
    for (const auto& sink : this->row_sinks_)
      if (sink.row == row) sink.sensor->publish_state(screen.row(row));
#endif
    return;
  }
  if (row != 1) return;
#ifdef USE_BINARY_SENSOR
  const uint32_t flags = screen.symbol_flags();
  for (const auto& sink : this->symbol_sinks_)
    sink.sensor->publish_state((flags & sink.mask) != 0);
#endif
#ifdef USE_TEXT_SENSOR
  if (this->compressor_state_sink_ != nullptr) {
    char state_text[48];
    describe_symbol_state(screen.symbol_flags(), state_text,
                          sizeof(state_text));
    this->compressor_state_sink_->publish_state(state_text);
  }
  for (const auto& sink : this->row_sinks_)
    if (sink.row == 1) sink.sensor->publish_state(row1_hex);
#endif
}

void EntityPublisher::publish_observation(const FrameView& view,
                                          const BusObservation& observation,
                                          const char* payload_hex) {
#ifdef USE_TEXT_SENSOR
  // F2025 sensor block: passive decode only, we are not part of that exchange
  // (commands.md)
  if (observation.f2025_sensor) {
    for (const auto& sink : this->f2025_word_hex_sinks_) {
      int16_t raw = 0;
      if (observation.f2025_word(sink.first, &raw)) {
        char word_hex[8];
        std::snprintf(word_hex, sizeof(word_hex), "0x%04X",
                      (unsigned)(uint16_t)raw);
        sink.second->publish_state(word_hex);
      }
    }
  }
#endif
#ifdef USE_SENSOR
  // generic F2025 answer register: u16/s16 LE at a byte offset, scaled
  // (commands.md)
  if (observation.f2025_frame) {
    for (const auto& sink : this->f2025_reg_sinks_) {
      if (sink.first.cmd != view.cmd) continue;
      float value = 0;
      if (f2025_register(view, sink.first.offset, sink.first.is_signed,
                         sink.first.scale, &value))
        sink.second->publish_state(value);
    }
  }
#endif
#ifdef USE_TEXT_SENSOR
  // F2025 frame hex for the decoding watch (commands.md)
  if (observation.f2025_frame) {
    for (const auto& sink : this->f2025_frame_hex_sinks_)
      if (sink.first == view.cmd) sink.second->publish_state(payload_hex);
  }
#endif
}

void EntityPublisher::publish_key_name(uint8_t key) {
#ifdef USE_TEXT_SENSOR
  if (this->key_name_sink_ != nullptr)
    this->key_name_sink_->publish_state(this->key_name(key));
#endif
}

const char* EntityPublisher::key_name(uint8_t key) const {
  return key < KEY_NAMES_N ? KEY_NAMES[key] : "?";
}

void EntityPublisher::publish_summary(const SummarySnapshot& summary) {
#ifdef USE_SENSOR
  for (const auto& sink : this->counter_sinks_) {
    auto* sensor_ptr = sink.second;
    switch (sink.first) {
      case 0:
        sensor_ptr->publish_state(summary.frames_ok);
        break;
      case 1:
        sensor_ptr->publish_state(summary.frames_bad);
        break;
      case 2:
        sensor_ptr->publish_state(summary.polls_own);
        break;
      case 3:
        sensor_ptr->publish_state(summary.polls_other);
        break;
      case 4:
        sensor_ptr->publish_state(summary.tx_sent);
        break;
      case 5:
        sensor_ptr->publish_state(summary.anomalies);
        break;
      case 6:
        sensor_ptr->publish_state(summary.echo_filtered);
        break;
      case 7:
        sensor_ptr->publish_state(summary.wire_overflow);
        break;
      case 8:
        sensor_ptr->publish_state(summary.parity_errors);
        break;
      case 9:
        sensor_ptr->publish_state(summary.framing_errors);
        break;
    }
  }
  if (this->gap_sink_ != nullptr)
    this->gap_sink_->publish_state(summary.gap_seconds);
#endif
}

void EntityPublisher::publish_polled(bool fresh) {
#ifdef USE_BINARY_SENSOR
  if (this->polled_sink_ != nullptr) this->polled_sink_->publish_state(fresh);
#endif
}

}  // namespace esphome::nibe

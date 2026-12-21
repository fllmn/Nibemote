#pragma once

#include <array>
#include <stddef.h>
#include <stdint.h>

#include <string>

namespace esphome::nibe {

/// Immutable-by-convention input to display renderers and HTTP adapters.
/// Produced on the task side; no transport, parser, or ESPHome entity types are
/// required.
struct DisplaySnapshot {
  static constexpr size_t SYMBOL_CAPACITY = 3;

  std::string row2;
  std::string row3;
  std::string row4;
  std::array<uint8_t, SYMBOL_CAPACITY> symbol_bytes{};
  uint8_t symbol_count{0};
  uint32_t flags{0};
  uint8_t knob_position{127};
  uint8_t knob_center{127};
  bool allow_key_controls{false};
  bool allow_raw_experiments{false};

  uint8_t symbols_len() const { return this->symbol_count; }
  uint8_t symbol(size_t index) const {
    return index < this->symbol_count && index < this->symbol_bytes.size()
               ? this->symbol_bytes[index]
               : 0;
  }
  uint32_t symbol_flags() const { return this->flags; }
  uint8_t knob() const { return this->knob_position; }
};

/// Task-side callbacks used by the HTTP adapter. Function pointers avoid adding
/// virtual dispatch to NibeBus and mirror the transport's existing EngineHooks
/// pattern.
struct DisplayWebHooks {
  void* context{nullptr};
  DisplaySnapshot (*snapshot)(void* context) = nullptr;
  void (*action)(void* context, const std::string& action) = nullptr;
  void (*raw_frame)(void* context, const std::string& hex,
                    bool add_checksum) = nullptr;
};

/// Pure rendering entry points; HTTP transport and NibeBus are not involved.
std::string build_display_json(const DisplaySnapshot& snapshot);
std::string build_display_page(const DisplaySnapshot& snapshot);

}  // namespace esphome::nibe

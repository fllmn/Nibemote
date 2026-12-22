#pragma once

#include <array>
#include <stddef.h>
#include <stdint.h>

#include "nibe_codec.h"

namespace esphome::nibe {

/// CMD_SENSOR carries nine little-endian words followed by a pad byte
/// (docs/commands.md).
static constexpr size_t F20XX_WORD_COUNT = 9;

/// Task-side decode results passed from the observer to entity/log adapters.
/// This type deliberately has no transport, profile, or ESPHome dependencies.
struct BusObservation {
  bool f20xx_frame{false};
  bool f20xx_sensor{false};
  std::array<int16_t, F20XX_WORD_COUNT> f20xx_words{};
  std::array<bool, F20XX_WORD_COUNT> f20xx_word_valid{};

  bool register_answer{false};
  uint8_t register_number{0};

  /// Read one decoded word. False when the source frame did not contain that
  /// word.
  bool f20xx_word(uint8_t index, int16_t* raw) const;
};

/// Always-on, task-side observation of foreign-node traffic.
/// Display-slot handling and all transmission remain outside this module.
class BusObserver {
 public:
  /// A poll opens an exchange and can close a pending register request/answer
  /// pairing.
  void on_poll(uint16_t polled_address);

  /// Decode the foreign-node portions of a frame into an adapter-neutral
  /// snapshot.
  BusObservation observe(const FrameView& frame) const;

  /// Update passive 0x72 pairing at the same point in dispatch as the original
  /// engine. Kept separate from observe() so entity publication retains its
  /// original ordering.
  void observe_register(const FrameView& frame, uint16_t polled_address,
                        BusObservation& observation);

 private:
  RegisterPairing register_pairing_;
};

}  // namespace esphome::nibe

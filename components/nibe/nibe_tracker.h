#pragma once

#include <stddef.h>
#include <stdint.h>

#include "nibe_frame.h"

namespace esphome::nibe {

// Wire-measured engine timings the tracker arms replies with (the facts live
// in docs/protocol.md). The hub's own timings (poll reply, paced feed) stay
// in nibe_bus.h.
static constexpr uint32_t GRANT_FRAME_DELAY_US =
    160;  // granted frames start ~+160 us
static constexpr uint32_t FRAME_CLOSE_DELAY_US =
    670;  // sender-closes: our ETX ~+670 us

/// The emission actions the slot tracker triggers, crossing back to the hub
/// through function pointers — the same pattern as the transport's
/// EngineHooks. The tracker itself is plain C++: drivable in tests next to
/// the task-side parser, IRAM-resident on device.
struct TrackerHooks {
  void* context{nullptr};
  bool (*emulating)(void* context) = nullptr;  // the TX gate (ADR-0002)
  void (*arm_frame_reply)(void* context, uint32_t ts,
                          uint32_t delay_us) = nullptr;
  void (*arm_ctrl_reply)(void* context, uint8_t ctrl_byte, uint32_t ts,
                         uint32_t delay_us) = nullptr;
  void (*void_paced_feed)(void* context) =
      nullptr;  // a poll pair voids an in-flight feed
};

/// The ISR slot tracker as its own module: poll pair, our slot, grant, close,
/// frame boundaries — wire mechanics only, never checksums or meaning
/// (ADR-0001). The grant/close state lives here too; the hub's emission path
/// notifies the tracker (note_own_reply, note_paced_start, clear_enq_pending)
/// instead of sharing raw flags across the seam.
///
/// Checksum-blind by design: the tracker counts declared lengths, so a
/// checksum failure or a len-lie diverges from the task-side ExchangeParser
/// on purpose — the parser interprets, the tracker only knows positions.
/// tests/test_tracker.cpp pins both the agreements and the known divergences.
class WireTracker {
 public:
  enum State : uint8_t {
    WS_BOUNDARY,    // exchange boundary: poll-pair candidate, frame start, or
                    // stray control
    WS_POLL_HI,     // seen the hi byte of a poll pair
    WS_CTRL,        // response slot of the just-polled node
    WS_FRAME_HDR,   // skipping sender hi/lo and len
    WS_FRAME_LEN,   // reading the declared data length
    WS_FRAME_BODY,  // counting data bytes + checksum
    WS_POST_FRAME,  // frame delivered: expect ETX (an ACK may interleave)
    WS_HUNT,        // desynced: only ETX or a gap re-opens the boundary
  };

  void set_address(uint16_t address) { this->my_addr_ = address; }

  /// One wire byte. `marked` is the ninth bit (a boundary token on hardware).
  void IRAM_ATTR track_byte(uint8_t byte, uint32_t ts, bool marked,
                            const TrackerHooks& hooks);

  /// The bus fell silent: back to the boundary. enq_pending_ SURVIVES the gap
  /// (masters may grant an ENQ milliseconds later).
  void IRAM_ATTR on_gap() { this->state_ = WS_BOUNDARY; }

  // ---- emitter-side notifications (the hub's emission path) ----------------
  /// We replied to a poll: an ENQ means the next master ACK is our grant.
  void IRAM_ATTR note_own_reply(uint8_t ctrl_byte) {
    this->enq_pending_ = (ctrl_byte == CTRL_ENQ);
  }
  /// A paced frame started: no grant is pending and the close is owed.
  void IRAM_ATTR note_paced_start() {
    this->enq_pending_ = false;
    this->close_owed_ = true;
  }
  /// Kill switch between arm and fire: no grant may survive it.
  void IRAM_ATTR clear_enq_pending() { this->enq_pending_ = false; }

  // ---- state the hub and the tests read ------------------------------------
  State IRAM_ATTR state() const { return this->state_; }
  bool IRAM_ATTR in_ctrl_slot() const { return this->state_ == WS_CTRL; }
  bool IRAM_ATTR slot_ours() const { return this->slot_ours_; }
  bool IRAM_ATTR enq_pending() const { return this->enq_pending_; }
  bool IRAM_ATTR close_owed() const { return this->close_owed_; }

 private:
  State state_{WS_BOUNDARY};
  uint16_t my_addr_{0};
  uint8_t poll_hi_byte_{0};
  uint8_t hdr_bytes_remaining_{0};
  uint16_t body_bytes_remaining_{0};
  bool slot_ours_{false};
  bool enq_pending_{false};
  bool close_owed_{false};
};

}  // namespace esphome::nibe

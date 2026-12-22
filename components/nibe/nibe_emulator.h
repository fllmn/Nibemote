#pragma once

#include <stddef.h>
#include <stdint.h>

#include "nibe_codec.h"
#include "nibe_profile.h"
#include "nibe_queries.h"
#include "nibe_tx_policy.h"

namespace esphome::nibe {

/// Push receipts: a master push in our slot is receipt-ACKed late, when the
/// line has been quiet (protocol.md). Emulator policy, not a wire fact.
static constexpr uint32_t PUSH_ACK_DELAY_US = 15400;

/// The clock fields a 0xD4 answer needs, as plain values: the hub reads its
/// time source (an ESPHome type) and hands the module this.
struct ClockFields {
  bool valid{false};
  uint16_t year{0};
  uint8_t month{0};
  uint8_t day{0};
  uint8_t hour{0};
  uint8_t minute{0};
  uint8_t second{0};
  uint8_t day_of_week{0};
};

/// What the emulator decided for one master frame. The hub executes and logs;
/// the module only decides — task side, plain C++, no ESPHome, no logging.
struct EmulatorDecisions {
  bool queue_menu_reply{false};   // 0x62 -> send CMD_MENU2 [0x0F]
  bool queue_clock_reply{false};  // 0xD4 -> send CMD_CLOCK clock_data
  uint8_t clock_data[7]{};
  bool clock_invalid{false};  // 0xD4 asked, our clock not synced/valid
  bool stage_answer{false};   // an in-window answer is owed (rides the grant)
  uint8_t answer_cmd{0};
  uint8_t answer_data[4]{};
  uint8_t answer_len{0};
  bool register_answer{false};  // the staged answer is a 0x72 register answer
  uint8_t register_number{0};
  uint8_t register_value{0};
  bool report_answer{false};        // the staged answer is the RE 10 report
  bool report_out_of_range{false};  // 0x33 asked, temp outside empirical range
  int16_t report_temp_tenths{0};
  bool push_receipt_overflow{false};  // more pushes than the ring holds
};

/// The own-slot emulator policy, extracted from the hub: what the selected
/// node answers to master pushes, the cmd-0x40 data[1] source, the RE 10
/// report state, and the push-receipt ring. Task context only. The TX gate
/// (emulating()) is evaluated by the caller and passed in, so the ISR-safe
/// conjunction stays at the hub seam (ADR-0002); every capability question
/// goes to the TxPolicy module (one matrix, one place).
class NodeEmulator {
 public:
  NodeEmulator(const NodeProfile& profile, const TxPolicy& policy)
      : profile_(profile), policy_(policy) {}

  // ---- clock answer parameter (not a gate; the gate is TxPolicy) -----------
  void set_d4_tail(uint8_t tail) { this->d4_tail_ = tail; }
  uint8_t d4_tail() const { return this->d4_tail_; }

  // ---- cmd-0x40 data[1] source and the RE 10 report state ------------------
  /// Panel relay byte, or the RE 10 shared setpoint byte (commands.md).
  uint8_t request_byte() const {
    return this->profile_.allow_temperature_report
               ? this->report_state_.setpoint_byte
               : this->request_byte_;
  }
  /// True when the value aliased the report setpoint — the hub then updates
  /// the screen knob, which it owns.
  bool set_request_byte(uint8_t value) {
    if (this->profile_.allow_temperature_report) {
      this->report_state_.set_setpoint_byte(value);
      return true;
    }
    this->request_byte_ = value;
    return false;
  }
  /// Config-time setpoint write (report_setpoint_byte). False when the profile
  /// has no temperature report — the hub then leaves the screen knob alone.
  bool set_report_setpoint_byte(uint8_t value) {
    if (!this->profile_.allow_temperature_report) return false;
    this->report_state_.set_setpoint_byte(value);
    return true;
  }
  /// The cmd-0x40 key/knob frame grammar for the selected profile. Panel (and
  /// room-unit non-knob keys): [key, value, 0, 0]. Room-unit knob frames share
  /// the report layout [id, setpoint, count_hi, count_lo] — keeping the
  /// measured count in data[2..3] avoids the dashed repaint a panel-style
  /// 00 00 field causes. False when the room-unit temperature is outside the
  /// empirical encoded range (the hub logs and drops the frame).
  bool plan_key_frame(uint8_t key, uint8_t value, uint8_t out[4]) const {
    if (key == KEY_KNOB && this->profile_.allow_temperature_report) {
      return re10_encode_report(this->report_state_.temp_tenths, key, value,
                                out);
    }
    out[0] = key;
    out[1] = value;
    out[2] = 0;
    out[3] = 0;
    return true;
  }
  /// Apply a clamped knob placement to the report state. Returns true when a
  /// knob frame should be queued: the panel queues every explicit placement;
  /// the room unit aliases the placement to the report setpoint (the shared
  /// data[1] source for content requests, keys and reports) and suppresses
  /// duplicate frames.
  bool apply_knob_placement(uint8_t bounded, bool placement_changed) {
    if (!this->profile_.allow_temperature_report) return true;
    this->report_state_.set_setpoint_byte(bounded);
    return placement_changed;
  }
  /// The RE 10 report-owned state (hypotheses.md 7).
  Re10ReportState& report_state() { return this->report_state_; }
  const Re10ReportState& report_state() const { return this->report_state_; }
  /// A real change increments the version the report query reads; duplicates
  /// and profile-disallowed writes are ignored.
  bool set_probe_temp_tenths(int16_t tenths) {
    if (!this->profile_.allow_temperature_report ||
        this->report_state_.temp_tenths == tenths)
      return false;
    this->report_state_.temp_tenths = tenths;
    this->report_state_.temp_version++;
    return true;
  }
  int16_t probe_temp_tenths() const {
    return this->profile_.allow_temperature_report
               ? this->report_state_.temp_tenths
               : 0;
  }

  // ---- master-push decisions ------------------------------------------------
  /// True when this frame is a clock query the emulator would answer — the hub
  /// reads its time source only when a decision needs it.
  bool needs_clock(const FrameView& view, bool in_our_slot,
                   bool emulating) const {
    return this->policy_.allow(TxRequest::CLOCK_REPLY, emulating).allowed &&
           view.sender == ADDR_VVM300 && in_our_slot && view.cmd == CMD_CLOCK;
  }

  /// One master frame: the answer decisions plus the push-receipt arm. `clock`
  /// is non-null only when needs_clock() held and the hub read its time
  /// source; `ts` arms the push receipt.
  EmulatorDecisions on_master_frame(const FrameView& view, bool in_our_slot,
                                    bool emulating, const ClockFields* clock,
                                    uint32_t ts);

  /// The push-receipt tick: fire ONE aged receipt when the line is quiet.
  enum class PushAck : uint8_t { NONE, ACK, ENQ };
  PushAck push_ack_tick(uint32_t now_us, uint32_t rx_silence_us, bool emulating,
                        bool answer_pending);

 private:
  const NodeProfile& profile_;
  const TxPolicy& policy_;
  uint8_t d4_tail_{0x01};
  uint8_t request_byte_{0x88};  // panel-only relaid system value
  Re10ReportState report_state_{};
  // Push receipts: a loop-only ring — on_master_frame arms, push_ack_tick
  // fires.
  uint32_t push_acks_[4]{};
  uint8_t push_ack_write_idx_{0};
  uint8_t push_ack_read_idx_{0};
};

}  // namespace esphome::nibe

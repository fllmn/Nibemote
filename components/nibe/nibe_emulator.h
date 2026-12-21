#pragma once

#include <stddef.h>
#include <stdint.h>

#include "nibe_codec.h"
#include "nibe_profile.h"
#include "nibe_queries.h"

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
/// conjunction stays at the hub seam (ADR-0002); profile capabilities are
/// resolved here with the nibe_profile.h helpers (ADR-0005).
class NodeEmulator {
 public:
  explicit NodeEmulator(const NodeProfile& profile) : profile_(profile) {}

  // ---- resolved config (task side) ----------------------------------------
  void set_menu_reply(bool enable) {
    this->menu_reply_ = resolve_menu_reply(this->profile_, enable);
  }
  bool menu_reply_enabled() const {
    return resolve_menu_reply(this->profile_, this->menu_reply_);
  }
  void set_clock_reply(bool enable) {
    this->d4_reply_ = resolve_clock_reply(this->profile_, enable);
  }
  bool clock_reply_enabled() const {
    return resolve_clock_reply(this->profile_, this->d4_reply_);
  }
  void set_d4_tail(uint8_t tail) { this->d4_tail_ = tail; }
  uint8_t d4_tail() const { return this->d4_tail_; }
  void set_temp_probe(bool on) {
    this->temp_probe_ = resolve_temperature_report(this->profile_, on);
  }
  bool temperature_answer_enabled() const {
    return resolve_temperature_report(this->profile_, this->temp_probe_);
  }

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
    return emulating && this->clock_reply_enabled() &&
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
  bool menu_reply_{false};
  bool d4_reply_{false};
  bool temp_probe_{false};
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

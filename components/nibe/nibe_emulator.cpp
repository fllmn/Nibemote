#include "nibe_emulator.h"

#include <string.h>

namespace esphome::nibe {

EmulatorDecisions NodeEmulator::on_master_frame(const FrameView& view,
                                                bool in_our_slot,
                                                bool emulating,
                                                const ClockFields* clock,
                                                uint32_t ts) {
  EmulatorDecisions decisions;
  const uint8_t cmd = view.cmd;
  const uint16_t sender = view.sender;

  // menu request 0x62: the panel answers [0x0F] (commands.md)
  if (this->policy_.allow(TxRequest::MENU_REPLY, emulating).allowed &&
      sender == ADDR_VVM300 && in_our_slot && cmd == CMD_MENU2) {
    decisions.queue_menu_reply = true;
  }

  // clock query 0xD4: 7-byte BCD + day-of-week reply; opt-in — it sets the
  // master's clock (protocol.md)
  if (this->policy_.allow(TxRequest::CLOCK_REPLY, emulating).allowed &&
      sender == ADDR_VVM300 && in_our_slot && cmd == CMD_CLOCK) {
    if (clock == nullptr || !clock->valid) {
      decisions.clock_invalid = true;
    } else {
      const uint8_t tail_byte =
          d4_tail_byte(this->d4_tail_, clock->day_of_week);
      encode_d4_clock(clock->year, clock->month, clock->day, clock->hour,
                      clock->minute, clock->second, tail_byte,
                      decisions.clock_data);
      decisions.queue_clock_reply = true;
    }
  }

  // The master reads our register block (it sweeps 0x40..0xBF at startup).
  // Answer in-window the way the real panel does: the delayed reply becomes
  // ENQ and the grant delivers this frame.
  bool answered = false;
  if (this->policy_.allow(TxRequest::REGISTER_ANSWER, emulating).allowed &&
      in_our_slot && sender == ADDR_VVM300 && cmd == CMD_REG_READ) {
    uint8_t reg = 0;
    uint8_t value = 0;
    if (parse_register_request(view, &reg) &&
        panel_register_value(reg, &value)) {
      decisions.stage_answer = true;
      decisions.answer_cmd = CMD_REG_READ;
      decisions.answer_data[0] = REG_PREFIX;
      decisions.answer_data[1] = reg;
      decisions.answer_data[2] = value;
      decisions.answer_len = 3;
      decisions.register_answer = true;
      decisions.register_number = reg;
      decisions.register_value = value;
      answered = true;
    }
  }
  // RE 10 temperature probe (hypotheses.md 7): a master 0x33 push gets an
  // in-window answer — the receipt slot ENQs and the grant delivers this
  // report frame. Both report paths share the empirical LOWER-BRANCH encoder;
  // invalid/out-of-range temperatures get no answer.
  if (!answered &&
      this->policy_.allow(TxRequest::TEMP_REPORT, emulating).allowed &&
      in_our_slot && sender == ADDR_VVM300 && cmd == CMD_ONE_SHOT_33) {
    uint8_t data[4];
    if (re10_encode_report(this->report_state_.temp_tenths,
                           this->report_state_.id,
                           this->report_state_.setpoint_byte, data)) {
      decisions.stage_answer = true;
      decisions.answer_cmd = this->report_state_.cmd;
      memcpy(decisions.answer_data, data, sizeof(data));
      decisions.answer_len = sizeof(data);
      decisions.report_answer = true;
      decisions.report_temp_tenths = this->report_state_.temp_tenths;
      answered = true;
    } else {
      decisions.report_out_of_range = true;
      decisions.report_temp_tenths = this->report_state_.temp_tenths;
    }
  }

  // a valid frame in our slot is receipt-ACKed late, when quiet (protocol.md)
  if (in_our_slot &&
      this->policy_.allow(TxRequest::PUSH_RECEIPT, emulating).allowed) {
    const uint8_t write_idx = this->push_ack_write_idx_;
    if ((uint8_t)(write_idx - this->push_ack_read_idx_) < 4) {
      this->push_acks_[write_idx % 4] = ts;
      this->push_ack_write_idx_ = (uint8_t)(write_idx + 1);
    } else {
      // more pushes than the panel would queue receipts for
      decisions.push_receipt_overflow = true;
    }
  }
  return decisions;
}

NodeEmulator::PushAck NodeEmulator::push_ack_tick(uint32_t now_us,
                                                  uint32_t rx_silence_us,
                                                  bool emulating,
                                                  bool answer_pending) {
  if (!this->policy_.allow(TxRequest::PUSH_RECEIPT, emulating).allowed)
    return PushAck::NONE;
  const uint8_t read_idx = this->push_ack_read_idx_;
  if ((uint8_t)(this->push_ack_write_idx_ - read_idx) == 0)
    return PushAck::NONE;
  if (rx_silence_us < 2500)
    return PushAck::NONE;  // mid-burst: never collide with the stream
  const uint32_t armed_at_us = this->push_acks_[read_idx % 4];
  if ((now_us - armed_at_us) < PUSH_ACK_DELAY_US)
    return PushAck::NONE;  // render lag not elapsed yet
  // pop: refused sends still drop, never retried
  this->push_ack_read_idx_ = (uint8_t)(read_idx + 1);
  // a master register read is owed an answer: use the receipt slot to ENQ,
  // the grant delivers the frame
  return answer_pending ? PushAck::ENQ : PushAck::ACK;
}

}  // namespace esphome::nibe

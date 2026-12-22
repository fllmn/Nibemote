#include "nibe_wire.h"

namespace esphome::nibe {

void ExchangeParser::reset() {
  this->state_ = P_BOUNDARY;
  this->in_our_slot_ = false;
  this->frame_data_index_ = 0;
  this->len_rescue_armed_ = true;
}

void ExchangeParser::feed(const WireRecord& record) {
  if ((record.flags & WRF_GAP) != 0) {
    this->gap_(record.ts);
    return;
  }
  this->current_byte_marked_ = (record.flags & WRF_MARKED) != 0;
  this->byte_(record.byte, record.ts);
}

void ExchangeParser::byte_(uint8_t byte, uint32_t timestamp_us) {
  // intra-frame byte-gap tracking (diagnostics): body bytes only — the leading
  // gap belongs to the exchange
  if (this->state_ >= P_F_SENDER_HI && this->state_ <= P_F_CHK) {
    uint32_t byte_gap_us = timestamp_us - this->last_byte_timestamp_us_;
    if (byte_gap_us > this->frame_max_gap_us_) {
      this->frame_max_gap_us_ = byte_gap_us;
    }
  }
  this->last_byte_timestamp_us_ = timestamp_us;

  switch (this->state_) {
    case P_BOUNDARY:
      this->boundary_(byte, timestamp_us);
      break;
    case P_POLL_HI:
      this->poll_lo_(byte, timestamp_us);
      break;
    case P_CTRL:
      this->ctrl_(byte, timestamp_us);
      break;
    case P_F_SENDER_HI:
      this->sender_ = (static_cast<uint16_t>(byte)) << 8;
      this->running_xor_ ^= byte;
      this->state_ = P_F_SENDER_LO;
      break;
    case P_F_SENDER_LO:
      this->sender_ |= byte;
      this->running_xor_ ^= byte;
      this->state_ = P_F_LEN;
      break;
    case P_F_LEN:
      this->frame_data_length_ = byte;
      this->frame_data_index_ = 0;
      this->running_xor_ ^= byte;
      if (byte > FRAME_MAX_DATA) {  // declared len exceeds the buffer: resync
                                    // rather than over-read
        this->sink_->on_anomaly(timestamp_us, AN_FRAME_ABORT);
        this->state_ = P_HUNT;
      } else if (byte == 0) {
        this->state_ = P_F_CHK;
      } else {
        this->state_ = P_F_DATA;
      }
      break;
    case P_F_DATA:
      if (this->frame_data_index_ < FRAME_MAX_DATA) {
        this->frame_data_[this->frame_data_index_] = byte;
      }
      this->frame_data_index_++;
      this->running_xor_ ^= byte;
      if (this->frame_data_index_ >= this->frame_data_length_) {
        this->state_ = P_F_CHK;
      }
      break;
    case P_F_CHK:
      this->chk_(byte, timestamp_us);
      break;
    case P_POST_FRAME:
      this->post_frame_(byte, timestamp_us);
      break;
    case P_HUNT:
      if (byte == CTRL_ETX) {
        this->sink_->on_ctrl(timestamp_us, byte, 0, this->current_byte_marked_);
        this->state_ = P_BOUNDARY;
      }
      break;
  }
}

/// Boundary byte dispatch: poll-pair hi candidates, stray control bytes, or a
/// frame start.
void ExchangeParser::boundary_(uint8_t byte, uint32_t timestamp_us) {
  if (is_poll_hi(byte)) {  // poll hi: nodes are 00xx (VVM accessories/display),
                           // F20xx = 41xx
    this->poll_high_byte_ = byte;
    this->state_ = P_POLL_HI;
  } else if (is_ctrl_byte(byte)) {
    this->sink_->on_ctrl(timestamp_us, byte, 0, this->current_byte_marked_);
  } else {
    this->begin_frame_(byte);
  }
}

/// Second byte of a poll pair: the polled slot opens.
void ExchangeParser::poll_lo_(uint8_t byte, uint32_t timestamp_us) {
  uint16_t address = (static_cast<uint16_t>(this->poll_high_byte_) << 8) | byte;
  this->polled_address_ = address;
  this->in_our_slot_ = (address == this->node_address_);
  this->sink_->on_poll(timestamp_us, address);
  this->state_ = P_CTRL;
}

/// Response/continuation slot of the just-polled exchange.
void ExchangeParser::ctrl_(uint8_t byte, uint32_t timestamp_us) {
  if (is_ctrl_byte(byte)) {
    this->sink_->on_ctrl(timestamp_us, byte, this->polled_address_,
                         this->current_byte_marked_);
    this->state_ = P_BOUNDARY;
  } else if (is_poll_hi(byte)) {
    // node silent; master moved straight to the next poll
    this->poll_high_byte_ = byte;
    this->state_ = P_POLL_HI;
  } else {
    // a frame arrives into the slot (rows after our ACK) or from a node after
    // its ENQ/grant
    this->begin_frame_(byte);
  }
}

void ExchangeParser::begin_frame_(uint8_t command) {
  this->cmd_ = command;
  this->running_xor_ = command;
  this->frame_max_gap_us_ = 0;  // fresh intra-frame spacing measurement
  this->state_ = P_F_SENDER_HI;
}

void ExchangeParser::chk_(uint8_t byte, uint32_t timestamp_us) {
  if (byte != this->running_xor_ && this->len_rescue_armed_) {
    // len-lie rescue: some frames carry one byte more than len declares (0x71)
    // — absorb, retest chk, once per frame
    this->len_rescue_armed_ = false;
    if (this->frame_data_index_ < FRAME_MAX_DATA) {
      this->frame_data_[this->frame_data_index_++] = byte;
      this->frame_data_length_++;
      this->running_xor_ ^= byte;
    }
    this->sink_->on_len_rescue(timestamp_us, this->frame_data_length_);
    return;  // stay in P_F_CHK — the next byte is the new chk candidate
  }
  this->len_rescue_armed_ = true;
  if (byte != this->running_xor_) {
    this->frames_bad_++;
    this->sink_->on_frame_bad(timestamp_us, this->cmd_, this->sender_,
                              this->frame_data_length_);
    this->sink_->on_anomaly(timestamp_us, AN_DESYNC_HUNT);
    this->state_ = P_HUNT;
    return;
  }
  this->frames_ok_++;
  this->reported_frame_gap_us_ = this->frame_max_gap_us_;
  this->sink_->on_frame(timestamp_us, this->cmd_, this->sender_,
                        this->frame_data_, this->frame_data_index_,
                        this->in_our_slot_);
  this->state_ = P_POST_FRAME;
}

/// Frame is on the wire; expect the sender's ETX (an ACK may interleave).
void ExchangeParser::post_frame_(uint8_t byte, uint32_t timestamp_us) {
  if (byte == CTRL_ETX || byte == CTRL_ENQ) {
    // ETX closes the exchange; an ENQ from the polled node answers a master
    // push and re-arms the parse
    this->sink_->on_ctrl(timestamp_us, byte, 0, this->current_byte_marked_);
    this->state_ = P_BOUNDARY;
  } else if (byte == CTRL_ACK || byte == CTRL_NAK) {
    this->sink_->on_ctrl(timestamp_us, byte, 0, this->current_byte_marked_);
    // a grant or a receipt: if it granted us an answer, our own frame and close
    // never come back through RX, so the boundary is the only safe place to
    // wait for the next poll
    this->state_ = P_BOUNDARY;
  } else if (is_poll_hi(byte)) {
    // missing ETX; salvage by treating the pair as the next poll and move on
    this->sink_->on_anomaly(timestamp_us, AN_STRAY_CTRL);
    this->poll_high_byte_ = byte;
    this->state_ = P_POLL_HI;
  } else {
    this->sink_->on_anomaly(timestamp_us, AN_DESYNC_HUNT);
    this->state_ = P_HUNT;
  }
}

void ExchangeParser::gap_(uint32_t timestamp_us) {
  this->sink_->on_gap(timestamp_us,
                      timestamp_us - this->last_byte_timestamp_us_);
  this->state_ = P_BOUNDARY;
}

}  // namespace esphome::nibe

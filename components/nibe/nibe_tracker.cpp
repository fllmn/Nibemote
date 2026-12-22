#include "nibe_tracker.h"

namespace esphome::nibe {

/// Wire mechanics only: who was polled, when a grant/close is ours, where a
/// frame ends. No checksums, no meaning. Ported verbatim from the hub's
/// track_byte_ — the emission actions cross the TrackerHooks seam.
void IRAM_ATTR WireTracker::track_byte(uint8_t byte, uint32_t ts, bool marked,
                                       const TrackerHooks& hooks) {
  switch (this->state_) {
    case WS_BOUNDARY: {
      if (is_poll_hi(byte)) {  // poll hi: nodes are 00xx (VVM
                               // accessories/display), F2025 = 41xx
        this->poll_hi_byte_ = byte;
        this->state_ = WS_POLL_HI;
      } else if (byte == CTRL_ACK) {
        if (this->enq_pending_ && hooks.emulating(hooks.context)) {
          // only a poll pair revokes the grant: this ACK (across a gap) is ours
          // — deliver through the window
          hooks.arm_frame_reply(hooks.context, ts, GRANT_FRAME_DELAY_US);
          this->enq_pending_ = false;
        } else if (this->close_owed_ && hooks.emulating(hooks.context)) {
          // sender-closes: this ACK is the master's receipt for OUR frame — we
          // owe the ETX ~+670 us later
          hooks.arm_ctrl_reply(hooks.context, CTRL_ETX, ts,
                               FRAME_CLOSE_DELAY_US);
          this->close_owed_ = false;  // the close is armed/fired — exactly once
        }
      } else if (!is_ctrl_byte(byte)) {
        this->state_ = WS_FRAME_HDR;
        this->hdr_bytes_remaining_ =
            2;  // sender hi/lo; the len byte is read by WS_FRAME_LEN
      }
      break;
    }
    case WS_POLL_HI: {
      const uint16_t addr = ((uint16_t)this->poll_hi_byte_ << 8) | byte;
      this->slot_ours_ = (addr == this->my_addr_);
      this->enq_pending_ =
          false;  // a new exchange opened; the old grant is void
      hooks.void_paced_feed(
          hooks.context);  // any poll pair voids an in-flight feed
      if (this->slot_ours_)
        this->close_owed_ = false;  // the master moved on; no close is owed
      this->state_ = WS_CTRL;
      break;
    }
    case WS_CTRL:
      if (byte == CTRL_ACK) {
        if (this->enq_pending_ && this->slot_ours_) {
          // grant -> frames start ~+160 us (GRANT_FRAME_DELAY_US) — the queue
          // head is taken, never retried
          hooks.arm_frame_reply(hooks.context, ts, GRANT_FRAME_DELAY_US);
          this->enq_pending_ = false;
        }
        this->state_ = WS_BOUNDARY;
      } else if (is_ctrl_byte(byte)) {
        this->state_ = WS_BOUNDARY;
      } else if (is_poll_hi(byte)) {
        this->poll_hi_byte_ =
            byte;  // node silent; the master moved straight to the next poll
        this->state_ = WS_POLL_HI;
      } else {
        this->state_ = WS_FRAME_HDR;  // a frame in the slot (rows after
                                      // our ACK, or a node after its ENQ)
        this->hdr_bytes_remaining_ = 2;
      }
      break;
    case WS_FRAME_HDR:
      if (--this->hdr_bytes_remaining_ == 0) this->state_ = WS_FRAME_LEN;
      break;
    case WS_FRAME_LEN:
      if (byte > FRAME_MAX_DATA) {
        this->state_ = WS_HUNT;
      } else {
        this->body_bytes_remaining_ = (uint16_t)byte + 1;  // data + checksum
        this->state_ = WS_FRAME_BODY;
      }
      break;
    case WS_FRAME_BODY:
      if (marked) {
        // data bytes are unmarked (protocol.md); a marked byte here can only be
        // a genuine boundary token, so treat it as one rather than counting it
        // as payload
        if (is_poll_hi(byte)) {
          this->poll_hi_byte_ = byte;
          this->state_ = WS_POLL_HI;
          break;
        }
        if (byte == CTRL_ETX || byte == CTRL_ENQ) {
          this->state_ = WS_BOUNDARY;
          break;
        }
      }
      if (this->body_bytes_remaining_ > 0 && --this->body_bytes_remaining_ == 0)
        this->state_ = WS_POST_FRAME;
      break;
    case WS_POST_FRAME:
      if (byte == CTRL_ETX || byte == CTRL_ENQ) {
        this->state_ = WS_BOUNDARY;
      } else if (byte == CTRL_ACK || byte == CTRL_NAK) {
        if (this->enq_pending_ && hooks.emulating(hooks.context)) {
          // grant for the answer we ENQed after the master's push: deliver it,
          // then we owe the close
          hooks.arm_frame_reply(hooks.context, ts, GRANT_FRAME_DELAY_US);
          this->enq_pending_ = false;
        } else if (this->close_owed_ && hooks.emulating(hooks.context)) {
          // receipt for our answer frame: sender-closes
          hooks.arm_ctrl_reply(hooks.context, CTRL_ETX, ts,
                               FRAME_CLOSE_DELAY_US);
          this->close_owed_ = false;
        }
      } else if (is_poll_hi(byte)) {
        // missing ETX; salvage by treating the pair as the next poll and move
        // on
        this->poll_hi_byte_ = byte;
        this->state_ = WS_POLL_HI;
      } else {
        this->state_ = WS_HUNT;
      }
      break;
    case WS_HUNT:
      if (byte == CTRL_ETX) this->state_ = WS_BOUNDARY;
      break;
  }
}

}  // namespace esphome::nibe

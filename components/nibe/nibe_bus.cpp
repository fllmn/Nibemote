#include "nibe_bus.h"
#include "esphome/core/time.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace esphome::nibe {

static const char* const TAG = "nibe";

static const char* const KEY_NAMES[] = {"?", "PLUS", "MINUS", "?", "ENTER"};

static inline uint32_t IRAM_ATTR q_load_(volatile uint32_t* ptr) {
  return __atomic_load_n(ptr, __ATOMIC_ACQUIRE);
}
static inline void IRAM_ATTR q_store_(volatile uint32_t* ptr, uint32_t value) {
  __atomic_store_n(ptr, value, __ATOMIC_RELEASE);
}

/// SPSC ring push: one producer (ISR or the host loop) writes head, one
/// consumer writes tail.
template <typename T, size_t N>
IRAM_ATTR inline bool ring_push_(volatile uint32_t* head,
                                 volatile uint32_t* tail, T* ring,
                                 const T& record) {
  uint32_t head_index = q_load_(head);
  uint32_t next = (head_index + 1) % N;
  if (next == q_load_(tail)) return false;
  ring[head_index] = record;
  q_store_(head, next);
  return true;
}

static inline void hex_(char* out, size_t cap, const uint8_t* data,
                        size_t len) {
  size_t pos = 0;
  for (size_t i = 0; i < len && pos + 3 < cap; i++) {
    pos += (size_t)snprintf(out + pos, cap - pos, "%02X ", data[i]);
  }
}

// ------ engine side: ISR ingest + wire mechanics, task parse (ADR-0001) ------

void IRAM_ATTR NibeBus::push_wire_(uint8_t byte, uint32_t ts, uint8_t flags) {
  if (!ring_push_<WireRecord, WIRE_RING_N>(&this->wire_head_, &this->wire_tail_,
                                           this->wire_ring_,
                                           WireRecord{ts, byte, flags})) {
    this->wire_overflow_++;  // parser too slow: drop newest, and resync it on
                             // what survived
    this->wire_lost_ = true;
  }
}

void IRAM_ATTR NibeBus::push_wire_gap_(uint32_t ts) {
  if (!ring_push_<WireRecord, WIRE_RING_N>(&this->wire_head_, &this->wire_tail_,
                                           this->wire_ring_,
                                           WireRecord{ts, 0, WRF_GAP})) {
    this->wire_overflow_++;
    this->wire_lost_ = true;
  }
}

void IRAM_ATTR NibeBus::push_tx_notice_(uint32_t ts, uint8_t kind, uint8_t byte,
                                        uint8_t len) {
  // log only: a full notice ring drops, and the loop pumps the request queue
  // every pass regardless
  ring_push_<TxNotice, TX_NOTICE_N>(&this->tx_notice_head_,
                                    &this->tx_notice_tail_, this->tx_notices_,
                                    TxNotice{ts, kind, byte, len});
}

bool IRAM_ATTR NibeBus::reply_to_poll_(uint32_t ts, uint8_t ctrl_byte) {
  if (!this->emulating() || this->bus_ == nullptr) return false;
  if (!this->bus_->send_burst(&ctrl_byte, 1, ctrl_byte == CTRL_ENQ)) {
    this->tx_refused_++;
    this->push_tx_notice_(ts, TXN_REFUSED, 0, 0);
    return false;
  }
  this->tx_sent_++;
  this->enq_pending_ = (ctrl_byte == CTRL_ENQ);
  this->heard_since_tx_ = false;  // the next byte heard may be our own echo
  this->push_tx_notice_(ts, TXN_REPLY, ctrl_byte, 0);
  return true;
}

bool IRAM_ATTR NibeBus::start_paced_(const uint8_t* frame, uint8_t len,
                                     uint32_t ts) {
  if (len <= 1 || len > TX_FRAME_MAX) return false;
  // native cadence: every node paces its bytes ~650 us (protocol.md) —
  // contiguous bursts are never digested
  for (uint8_t i = 0; i < len; i++) {
    this->paced_buf_[i] = frame[i];
    this->tx_log_buf_[i] =
        frame[i];  // task-side mirror for the same-format log
  }
  this->tx_log_len_ = len;
  this->paced_len_ = len;
  this->paced_pos_ = 0;
  this->paced_start_us_ = ts;
  this->paced_prev_feed_us_ = 0;
  this->paced_gap_min_ = ~0u;
  this->paced_gap_max_ = 0;
  this->tx_sent_++;
  this->enq_pending_ = false;
  this->close_owed_ =
      true;  // granted-frame sender closes after the master's receipt
  this->push_tx_notice_(ts, TXN_FRAME, frame[0], len);
  this->feed_paced_(ts);  // byte 0 is due right now
  return true;
}

bool IRAM_ATTR NibeBus::deliver_frame_(uint32_t ts) {
  if (__atomic_load_n(&this->answer_pending_, __ATOMIC_ACQUIRE)) {
    // the delayed reply was ENQ because a master register read is owed an
    // answer: deliver it now
    uint8_t frame_buf[TX_FRAME_MAX];
    uint8_t len = this->answer_len_;
    for (uint8_t i = 0; i < len && i < TX_FRAME_MAX; i++)
      frame_buf[i] = this->answer_buf_[i];
    __atomic_store_n(&this->answer_pending_, false, __ATOMIC_RELEASE);
    return this->start_paced_(frame_buf, len, ts);
  }
  uint32_t head = q_load_(&this->tx_queue_head_);
  uint32_t tail = q_load_(&this->tx_queue_tail_);
  if ((head - tail + 2 * TX_QUEUE_N) % (2 * TX_QUEUE_N) == 0) return false;
  const PendingTx& pending = this->tx_queue_[tail % TX_QUEUE_N];
  if (pending.len <= 1)  // only whole frames are queued (send builds cmd..chk);
                         // the guard cannot fire
    return false;
  uint8_t frame_buf[TX_FRAME_MAX];
  memcpy(frame_buf, pending.buf, pending.len);
  // sender-closes: master receipt 06 -> our closing 03 (FRAME_CLOSE_DELAY_US);
  // no receipt = dying frame, never retried
  uint32_t next_tail = (tail + 1) % (2 * TX_QUEUE_N);
  q_store_(&this->tx_queue_tail_,
           next_tail);  // pop first: a refused send drops, never retries
  return this->start_paced_(frame_buf, pending.len, ts);
}

/// Feed one byte per native cadence step; BUSY retries the SAME byte; a poll
/// pair voids the feed (checked per byte)
void IRAM_ATTR NibeBus::feed_paced_(uint32_t now_us) {
  uint8_t pos = this->paced_pos_;
  uint8_t len = this->paced_len_;
  if (pos >= len || len == 0) return;
  const uint32_t cadence = this->byte_us_ + TX_BYTE_GAP_US;
  while (pos < len) {
    if (this->paced_len_ != len)
      return;  // voided mid-feed by a poll pair: leave the ISR's reset alone
    uint32_t due = this->paced_start_us_ + (uint32_t)pos * cadence;
    if ((int32_t)(now_us - due) < 0) break;
    uint8_t byte = this->paced_buf_[pos];
    if (!this->bus_->send_burst(&byte, 1, false)) {
      // BUSY = previous byte still draining (TX_DONE lag): this byte NOT sent —
      // retry the SAME byte next tick
      if (this->paced_len_ != len)
        return;  // voided while we were at the UART: nothing retries
      this->tx_refused_++;
      this->paced_pos_ = pos;
      return;
    }
    if (this->paced_prev_feed_us_ != 0) {
      uint32_t gap_us = now_us - this->paced_prev_feed_us_;
      if (gap_us < this->paced_gap_min_) this->paced_gap_min_ = gap_us;
      if (gap_us > this->paced_gap_max_) this->paced_gap_max_ = gap_us;
    }
    this->paced_prev_feed_us_ = now_us;
    pos++;
    if (pos == len)
      this->push_tx_notice_(now_us, TXN_FEED_DONE, 0,
                            0);  // feed-done marker (gap report)
  }
  this->paced_pos_ = pos;
}

void IRAM_ATTR NibeBus::rx_byte_(uint8_t byte, uint32_t ts, uint8_t flags) {
  const bool marked = (flags & rs485_bus::RXF_HB9) != 0;
  // hardware mutes the receiver while transmitting; this filter is
  // belt-and-braces (protocol.md). One-shot: only the FIRST byte heard after
  // our own reply can be its echo.
  const bool first_since_tx = !this->heard_since_tx_;
  this->heard_since_tx_ = true;
  if (first_since_tx && this->wire_state_ == WS_CTRL &&
      byte == this->last_reply_byte_ &&
      (ts - this->last_reply_ts_us_) < 4 * this->byte_us_) {
    this->echo_filtered_++;
    return;
  }
  this->track_byte_(byte, ts, marked);
  this->push_wire_(byte, ts, marked ? WRF_MARKED : 0);
}

/// Wire mechanics only: who was polled, when a grant/close is ours, where a
/// frame ends. No checksums, no meaning.
void IRAM_ATTR NibeBus::track_byte_(uint8_t byte, uint32_t ts, bool marked) {
  switch (this->wire_state_) {
    case WS_BOUNDARY: {
      if (is_poll_hi(byte)) {  // poll hi: nodes are 00xx (VVM
                               // accessories/display), F2025 = 41xx
        this->poll_hi_byte_ = byte;
        this->wire_state_ = WS_POLL_HI;
      } else if (byte == CTRL_ACK) {
        if (this->enq_pending_ && this->emulating()) {
          // only a poll pair revokes the grant: this ACK (across a gap) is ours
          // — deliver through the window
          this->arm_reply_(REPLY_FRAME, 0, ts, GRANT_FRAME_DELAY_US);
          this->enq_pending_ = false;
        } else if (this->close_owed_ && this->emulating()) {
          // sender-closes: this ACK is the master's receipt for OUR frame — we
          // owe the ETX ~+670 us later
          this->arm_reply_(REPLY_CTRL, CTRL_ETX, ts, FRAME_CLOSE_DELAY_US);
          this->close_owed_ = false;  // the close is armed/fired — exactly once
        }
      } else if (!is_ctrl_byte(byte)) {
        this->wire_state_ = WS_FRAME_HDR;
        this->hdr_bytes_remaining_ =
            2;  // sender hi/lo; the len byte is read by WS_FRAME_LEN
      }
      break;
    }
    case WS_POLL_HI: {
      const uint16_t addr = ((uint16_t)this->poll_hi_byte_ << 8) | byte;
      this->slot_ours_ = (addr == this->my_addr_);
      this->enq_pending_ =
          false;             // a new exchange opened; the old grant is void
      this->paced_pos_ = 0;  // any poll pair voids an in-flight paced feed
      this->paced_len_ = 0;
      if (this->slot_ours_)
        this->close_owed_ = false;  // the master moved on; no close is owed
      this->wire_state_ = WS_CTRL;
      break;
    }
    case WS_CTRL:
      if (byte == CTRL_ACK) {
        if (this->enq_pending_ && this->slot_ours_) {
          // grant -> frames start ~+160 us (GRANT_FRAME_DELAY_US) — the queue
          // head is taken, never retried
          this->arm_reply_(REPLY_FRAME, 0, ts, GRANT_FRAME_DELAY_US);
          this->enq_pending_ = false;
        }
        this->wire_state_ = WS_BOUNDARY;
      } else if (is_ctrl_byte(byte)) {
        this->wire_state_ = WS_BOUNDARY;
      } else if (is_poll_hi(byte)) {
        this->poll_hi_byte_ =
            byte;  // node silent; the master moved straight to the next poll
        this->wire_state_ = WS_POLL_HI;
      } else {
        this->wire_state_ = WS_FRAME_HDR;  // a frame in the slot (rows after
                                           // our ACK, or a node after its ENQ)
        this->hdr_bytes_remaining_ = 2;
      }
      break;
    case WS_FRAME_HDR:
      if (--this->hdr_bytes_remaining_ == 0) this->wire_state_ = WS_FRAME_LEN;
      break;
    case WS_FRAME_LEN:
      if (byte > FRAME_MAX_DATA) {
        this->wire_state_ = WS_HUNT;
      } else {
        this->body_bytes_remaining_ = (uint16_t)byte + 1;  // data + checksum
        this->wire_state_ = WS_FRAME_BODY;
      }
      break;
    case WS_FRAME_BODY:
      if (marked) {
        // data bytes are unmarked (protocol.md); a marked byte here can only be
        // a genuine boundary token, so treat it as one rather than counting it
        // as payload
        if (is_poll_hi(byte)) {
          this->poll_hi_byte_ = byte;
          this->wire_state_ = WS_POLL_HI;
          break;
        }
        if (byte == CTRL_ETX || byte == CTRL_ENQ) {
          this->wire_state_ = WS_BOUNDARY;
          break;
        }
      }
      if (this->body_bytes_remaining_ > 0 && --this->body_bytes_remaining_ == 0)
        this->wire_state_ = WS_POST_FRAME;
      break;
    case WS_POST_FRAME:
      if (byte == CTRL_ETX || byte == CTRL_ENQ) {
        this->wire_state_ = WS_BOUNDARY;
      } else if (byte == CTRL_ACK || byte == CTRL_NAK) {
        if (this->enq_pending_ && this->emulating()) {
          // grant for the answer we ENQed after the master's push: deliver it,
          // then we owe the close
          this->arm_reply_(REPLY_FRAME, 0, ts, GRANT_FRAME_DELAY_US);
          this->enq_pending_ = false;
        } else if (this->close_owed_ && this->emulating()) {
          // receipt for our answer frame: sender-closes
          this->arm_reply_(REPLY_CTRL, CTRL_ETX, ts, FRAME_CLOSE_DELAY_US);
          this->close_owed_ = false;
        }
      } else if (is_poll_hi(byte)) {
        // missing ETX; salvage by treating the pair as the next poll and move
        // on
        this->poll_hi_byte_ = byte;
        this->wire_state_ = WS_POLL_HI;
      } else {
        this->wire_state_ = WS_HUNT;
      }
      break;
    case WS_HUNT:
      if (byte == CTRL_ETX) this->wire_state_ = WS_BOUNDARY;
      break;
  }
}

void IRAM_ATTR NibeBus::gap_(uint32_t ts) {
  this->push_wire_gap_(ts);
  this->wire_state_ = WS_BOUNDARY;
  // enq_pending_ SURVIVES the gap: masters may grant an ENQ milliseconds later
}

// ------------------------------ task side ------------------------------

#ifdef USE_ESP32
void IRAM_ATTR NibeBus::poll_reply_tick_(void* arg) {
  // 125 us IRAM tick: paced frame bytes + delayed replies into the master's
  // listening window
  auto* self = static_cast<NibeBus*>(arg);
  uint32_t now = (uint32_t)esp_timer_get_time();
  self->feed_paced_(now);
  self->fire_pending_reply_(now);
}
#endif  // USE_ESP32

void IRAM_ATTR NibeBus::arm_reply_(uint8_t kind, uint8_t ctrl_byte, uint32_t ts,
                                   uint32_t delay_us) {
  // publish order: payload first, fire_at last — a re-arm before the fire
  // replaces the pending
  this->reply_kind_ = kind;
  this->reply_ctrl_byte_ = ctrl_byte;
  this->reply_delay_us_ = delay_us;  // the quiet-guard compares against this
  q_store_(&this->reply_fire_at_us_, ts + delay_us);
}

// consumer-side request purge: pops what at_poll_lo_ only peeks (tx_queue_tail_
// stays single-writer: tick/loop only)
void IRAM_ATTR NibeBus::purge_stale_requests_() {
  if (!this->emulating() || !this->screen_.any()) return;
  uint32_t head = q_load_(&this->tx_queue_head_);
  uint32_t tail = q_load_(&this->tx_queue_tail_);
  uint32_t tail_start = tail;
  while (head != tail && this->tx_queue_[tail % TX_QUEUE_N].repeatable)
    tail = (tail + 1) % (2 * TX_QUEUE_N);
  if (tail != tail_start)
    q_store_(&this->tx_queue_tail_,
             tail);  // requests expire at the first content row
}

void IRAM_ATTR NibeBus::fire_pending_reply_(uint32_t now_us) {
  this->purge_stale_requests_();
  uint32_t fire_at_us = q_load_(&this->reply_fire_at_us_);
  if (fire_at_us == 0 || (int32_t)(now_us - fire_at_us) < 0) return;
  // CAS claim (tick vs loop callers): payload snapshotted before the claim
  // stays paired to it; a failed CAS is not ours
  const uint8_t kind = this->reply_kind_;
  const uint8_t ctrl_byte = this->reply_ctrl_byte_;
  const uint32_t delay_us = this->reply_delay_us_;
  if (__sync_val_compare_and_swap(&this->reply_fire_at_us_, fire_at_us, 0u) !=
      fire_at_us)
    return;
  if (!this->emulating()) {
    this->enq_pending_ = false;
    return;  // kill switch between arm and fire: transmit nothing
  }
  // quiet-line guard: anything RX'd inside the arming window means the exchange
  // moved on — drop the reply
  if (this->bus_ != nullptr && this->bus_->rx_silence_us() < delay_us) {
    this->reply_drops_++;
    return;  // REPLY_FRAME: the queue head stays queued for the next grant
  }
  // never interleave a reply with our own paced frame in flight
  if (this->paced_pos_ < this->paced_len_) {
    this->reply_drops_++;
    return;
  }
  if (kind == REPLY_CTRL) {
    if (this->reply_to_poll_(now_us, ctrl_byte)) {
      this->last_reply_byte_ =
          ctrl_byte;  // echo discriminator, armed at the real TX moment
      this->last_reply_ts_us_ = now_us;
    }
  } else if (kind == REPLY_FRAME) {
    this->deliver_frame_(now_us);  // pops+sends the queue head (never retried)
  }
}

void NibeBus::set_request_byte(uint8_t value) {
  if (this->profile_.allow_temperature_report) {
    this->set_report_setpoint_byte(value);
    return;
  }
  this->request_byte_ = value;
}

void NibeBus::set_report_setpoint_byte(uint8_t value) {
  if (!this->profile_.allow_temperature_report) return;
  this->report_state_.set_setpoint_byte(value);
  this->screen_.set_knob(value);
}

void NibeBus::setup() {
  if (this->emulator_intent_ && !this->transmit_capable_())
    ESP_LOGE(TAG,
             "role emulator requires rs485_bus 'active: true' — refusing to "
             "transmit");
#ifndef USE_SWITCH
  // switchless builds (host harness): arm at setup and start the request cycle
  // — the panel's power-up behavior
  if (this->emulator_intent_ && this->transmit_capable_()) {
    this->armed_ = true;
    this->trigger_announce();
    ESP_LOGW(TAG,
             "no arm switch in this build: emulator armed at setup, requesting "
             "content");
  }
#endif
  if (this->bus_ != nullptr)
    this->byte_us_ =
        11u * (1000000u / this->bus_->get_baud_rate());  // 9-bit chars + stop
  this->parser_.set_sink(this);
  this->parser_.set_address(this->my_addr_);
  this->scheduler_.set_fill_target(TX_QUEUE_N / 2);
  if (this->profile_.allow_content_request)
    this->scheduler_.add(&this->content_query_);
  if (this->key_controls_enabled_()) this->scheduler_.add(&this->key_query_);
  if (this->profile_.allow_panel_experiments) {
    this->scheduler_.add(&this->register_query_);
    this->scheduler_.add(&this->menu_state_query_);
  }
  if (this->profile_.allow_temperature_report)
    this->scheduler_.add(&this->probe_report_query_);
  ESP_LOGCONFIG(TAG, "NibeBus: profile %s, %s role, address %04X",
                this->profile_.name, this->role_name(), this->my_addr_);
#ifdef USE_ESP32
  if (!this->emulator_intent_ || !this->transmit_capable_())
    return;  // sniffer builds never pace replies: skip the 125 us tick entirely
  if (this->reply_timer_ == nullptr) {
    esp_timer_create_args_t timer_args = {};
    timer_args.callback = &NibeBus::poll_reply_tick_;
    timer_args.arg = this;
    timer_args.name = "nibe_reply";
    timer_args.skip_unhandled_events = true;
    if (esp_timer_create(&timer_args, &this->reply_timer_) == ESP_OK)
      esp_timer_start_periodic(this->reply_timer_, 125);
    else
      ESP_LOGE(TAG, "poll-reply timer create failed");
  }
#endif
}

uint32_t NibeBus::live_tail_() {
  // once content is complete, requests are dead weight: look past them (the ISR
  // purges them for real)
  uint32_t tail = q_load_(&this->tx_queue_tail_);
  if (this->screen_.any()) {
    uint32_t head = q_load_(&this->tx_queue_head_);
    while (tail != head && this->tx_queue_[tail % TX_QUEUE_N].repeatable)
      tail = (tail + 1) % (2 * TX_QUEUE_N);
  }
  return tail;
}

bool NibeBus::queue_empty() {
  return q_load_(&this->tx_queue_head_) == this->live_tail_();
}

bool NibeBus::queue_has_once() {
  uint32_t head = q_load_(&this->tx_queue_head_);
  for (uint32_t index = this->live_tail_(); index != head;
       index = (index + 1) % (2 * TX_QUEUE_N))
    if (!this->tx_queue_[index % TX_QUEUE_N].repeatable) return true;
  return false;
}

uint32_t NibeBus::queue_used() {
  uint32_t head = q_load_(&this->tx_queue_head_);
  return (head - this->live_tail_() + 2 * TX_QUEUE_N) % (2 * TX_QUEUE_N);
}

bool NibeBus::send(uint8_t cmd, const uint8_t* data, size_t len,
                   Repeat repeat) {
  uint8_t frame[TX_FRAME_MAX];
  size_t frame_len =
      build_frame(frame, sizeof(frame), cmd, this->my_addr_, data, len);
  if (frame_len == 0 || frame_len > TX_FRAME_MAX - 1) return false;
  return this->queue_built_(frame, frame_len, repeat == Repeat::YES);
}

bool NibeBus::queue_raw_(const uint8_t* frame, size_t len) {
  // Armed-only panel experiment escape hatch. Arbitrary bytes are not part of
  // the room-unit profile's proven grammar, so that profile never exposes this
  // path.
  if (!this->profile_.allow_raw_experiments) {
    ESP_LOGW(TAG, "profile %s has no raw-frame experiment path",
             this->profile_.name);
    return false;
  }
  // checksum included — it is as powerful as a shell on the bus, which is why
  // the arm gate applies.
  if (!this->emulating()) {
    ESP_LOGW(TAG, "role is %s: raw frame not queued (refuses to transmit)",
             this->role_name());
    return false;
  }
  if (len < 5 || len > TX_FRAME_MAX - 1) {
    ESP_LOGW(TAG, "raw frame length %u outside [5,%u]", (unsigned)len,
             (unsigned)(TX_FRAME_MAX - 1));
    return false;
  }
  char hex_str[3 * TX_FRAME_MAX];
  hex_(hex_str, sizeof(hex_str), frame, len);
  ESP_LOGW(TAG, "queueing raw frame: %s (armed experiment)", hex_str);
  return this->queue_built_(frame, len, false);
}

bool NibeBus::queue_built_(const uint8_t* frame, size_t len, bool repeatable) {
  uint32_t head = q_load_(&this->tx_queue_head_);
  uint32_t tail = q_load_(&this->tx_queue_tail_);
  uint32_t used = (head + 2 * TX_QUEUE_N - tail) % (2 * TX_QUEUE_N);
  if (used >=
      TX_QUEUE_N) {  // 8 slots over mod-16 indices: count, never head==tail-1
    ESP_LOGW(TAG, "outbound queue full; frame %02X dropped", frame[0]);
    return false;
  }
  uint32_t next = (head + 1) % (2 * TX_QUEUE_N);
  PendingTx& slot = this->tx_queue_[head % TX_QUEUE_N];
  slot.len = (uint8_t)len;
  slot.repeatable = repeatable;
  memcpy(slot.buf, frame, len);
  q_store_(&this->tx_queue_head_, next);
  return true;
}

void NibeBus::refill_queries_() {
  // request pump: "40 <sys> 00 00" every poll until the FIRST content row
  // (protocol.md "The display slot")
  if (!this->emulating()) return;
  this->scheduler_.refill(*this);
}

bool NibeBus::queue_key(uint8_t key) {
  return this->queue_key_number(key, this->request_byte());
}

bool NibeBus::queue_key_number(uint8_t key, uint8_t value) {
  if (!this->key_controls_enabled_()) {
    ESP_LOGW(TAG,
             "profile %s has key/knob control disabled: key 0x%02X not queued",
             this->profile_.name, key);
    return false;
  }
  if (!this->emulating()) {
    ESP_LOGW(
        TAG,
        "role is %s: key 0x%02X val 0x%02X not queued (refuses to transmit)",
        this->role_name(), key, value);
    return false;
  }
  if (key == KEY_KNOB && this->profile_.allow_temperature_report) {
    // RE 10 knob frames share the report layout. Keeping the measured count in
    // data[2..3] avoids the dashed repaint caused by a panel-style 00 00 field.
    uint8_t data[4];
    if (!re10_encode_report(this->report_state_.temp_tenths, key, value,
                            data)) {
      ESP_LOGW(TAG, "RE 10 knob temperature is outside the encoded range");
      return false;
    }
    return this->send(CMD_KEY, data, sizeof(data), Repeat::NO);
  }
  return this->key_query_.press(*this, key, value);
}

bool NibeBus::queue_register_read() {
  if (!this->profile_.allow_panel_experiments) {
    ESP_LOGW(TAG, "profile %s has no panel register control: read not queued",
             this->profile_.name);
    return false;
  }
  if (!this->emulating()) {
    ESP_LOGW(
        TAG,
        "role is %s: register read 05 %02X not queued (refuses to transmit)",
        this->role_name(), this->register_address_);
    return false;
  }
  ESP_LOGI(TAG,
           "queueing 0x72 read 05 %02X (the master receipts it and does not "
           "answer; hypotheses.md 8)",
           this->register_address_);
  return this->register_query_.read(*this, this->register_address_);
}

bool NibeBus::queue_state_query() {
  if (!this->profile_.allow_panel_experiments) {
    ESP_LOGW(TAG,
             "profile %s has no panel menu-state control: query not queued",
             this->profile_.name);
    return false;
  }
  if (!this->emulating()) {
    ESP_LOGW(TAG,
             "role is %s: state query 0x32 not queued (refuses to transmit)",
             this->role_name());
    return false;
  }
  ESP_LOGI(TAG,
           "queueing 0x32 state query (master receipts it; no answer in the "
           "2026-11-24 test)");
  return this->menu_state_query_.ask(*this);
}

bool NibeBus::trigger_announce() {
  if (!this->profile_.allow_content_request) {
    ESP_LOGW(TAG, "profile %s has no content-request behavior",
             this->profile_.name);
    return false;
  }
  if (!this->emulating()) return false;
  // fresh request cycle after re-arm: the repeat pump re-runs until the first
  // content row
  this->screen_.clear_seen();
  this->content_query_.arm();
  this->scheduler_.reset_governor();
  this->refill_queries_();
  return true;
}

void NibeBus::tail_(uint32_t ts, char* out, size_t cap) {
  if (ts == 0) {
    out[0] = 0;  // synthetic loop-time events (no wire moment)
    return;
  }
  if (ts < this->last_event_ts_) {
    snprintf(
        out, cap, " @%lu",
        (unsigned long)ts);  // out-of-order (tx notice): no bogus wrap delta
    return;
  }
  uint32_t delta_us =
      ts - this->last_event_ts_;  // unsigned wrap-safety across rolls
  snprintf(out, cap, " @%lu (+%lu)", (unsigned long)ts,
           (unsigned long)delta_us);
  this->last_event_ts_ = ts;
}

static const char* ctrl_name_(uint8_t byte) {
  switch (byte) {
    case CTRL_ACK:
      return "ACK";
    case CTRL_ENQ:
      return "ENQ";
    case CTRL_ETX:
      return "ETX";
    case CTRL_NAK:
      return "NAK";
    default:
      return "?";
  }
}

/// Frame data for the exchange line: rows 2-4 as text, everything else as hex.
static void render_data_(char* out, size_t cap, uint8_t cmd,
                         const uint8_t* data, uint8_t len) {
  if (cap == 0) return;
  size_t pos = 0;
  if (cmd >= CMD_ROW_BASE + 1 && cmd <= CMD_ROW_BASE + 3) {
    for (uint8_t i = 0; i < len && data[i] != 0 && pos + 1 < cap; i++)
      out[pos++] = (data[i] >= 0x20 && data[i] < 0x7F) ? (char)data[i] : '.';
  } else {
    for (uint8_t i = 0; i < len && pos + 3 < cap; i++)
      pos += (size_t)snprintf(out + pos, cap - pos, "%s%02X", i ? " " : "",
                              data[i]);
  }
  out[pos] = 0;
}

void NibeBus::ex_start_(uint32_t ts, uint16_t addr) {
  this->ex_flush_();  // the previous window ended when this poll arrived
  this->ex_open_ = true;
  this->ex_addr_ = addr;
  this->ex_start_us_ = ts;
  this->ex_count_ = 0;
  this->ex_last_ms_ = esphome::millis();
}

void NibeBus::ex_add_(uint32_t ts, uint8_t kind, uint8_t cmd_or_ctrl,
                      uint16_t sender_or_addr, const uint8_t* data, uint8_t len,
                      bool marked) {
  if (!this->ex_open_ || this->ex_count_ >= EX_LOG_N) return;
  ExEntry& entry = this->ex_[this->ex_count_++];
  entry.ts = ts;
  entry.kind = kind;
  entry.cmd_or_ctrl = cmd_or_ctrl;
  entry.sender_or_addr = sender_or_addr;
  entry.marked = marked;
  entry.len = len > EX_LOG_DATA ? (uint8_t)EX_LOG_DATA : len;
  if (data != nullptr && entry.len > 0) memcpy(entry.data, data, entry.len);
  this->ex_last_ms_ = esphome::millis();
}

/// One transfer window, one line: `ex 00F9 @ts | tx 05 ENQ | rx 06 ACK | tx
/// 40[...] | tx 03 ETX`. Our transmissions are noticed after the fact, so
/// entries are sorted by their wire timestamp.
void NibeBus::ex_flush_() {
  if (!this->ex_open_) return;
  this->ex_open_ = false;
  if (this->ex_count_ == 0) {
    // window with only the poll: nobody answered. Other nodes (the 00FA boot
    // scan, nodes not up yet) are the useful case and show at level 1; our own
    // silent slot only at level 2.
    if (this->log_level_ >= 2 ||
        (this->log_level_ >= 1 && this->ex_addr_ != this->my_addr_))
      ESP_LOGI(TAG, "ex %04X @%lu | poll, no reply", this->ex_addr_,
               (unsigned long)this->ex_start_us_);
    return;
  }
  if (this->log_level_ < 1) return;
  for (uint8_t i = 1; i < this->ex_count_; i++) {
    ExEntry entry = this->ex_[i];
    int insertion_index = (int)i - 1;
    while (insertion_index >= 0 && this->ex_[insertion_index].ts > entry.ts) {
      this->ex_[insertion_index + 1] = this->ex_[insertion_index];
      insertion_index--;
    }
    this->ex_[insertion_index + 1] = entry;
  }
  char line[240];
  int pos = snprintf(line, sizeof(line), "ex %04X @%lu", this->ex_addr_,
                     (unsigned long)this->ex_start_us_);
  for (uint8_t i = 0;
       i < this->ex_count_ && pos > 0 && (size_t)pos < sizeof(line); i++) {
    const ExEntry& entry = this->ex_[i];
    const char* dir =
        (entry.kind == EX_CTRL_TX || entry.kind == EX_FRAME_TX) ? "tx" : "rx";
    if (entry.kind == EX_CTRL_TX || entry.kind == EX_CTRL_RX) {
      pos += snprintf(line + pos, sizeof(line) - (size_t)pos, " | %s %02X %s%s",
                      dir, entry.cmd_or_ctrl, ctrl_name_(entry.cmd_or_ctrl),
                      entry.marked ? "*" : "");
    } else {
      char data_str[3 * EX_LOG_DATA + 1];
      render_data_(data_str, sizeof(data_str), entry.cmd_or_ctrl, entry.data,
                   entry.len);
      pos += snprintf(line + pos, sizeof(line) - (size_t)pos,
                      " | %s %04X %02X[%s]", dir, entry.sender_or_addr,
                      entry.cmd_or_ctrl, data_str);
    }
  }
  ESP_LOGI(TAG, "%s", line);
}

void NibeBus::parse_wire_() {
  if (this->wire_lost_) {  // bytes were dropped: what survived is a torn stream
                           // — resync before using it
    this->wire_lost_ = false;
    this->parser_.reset();
  }
  uint32_t head = q_load_(&this->wire_head_);
  uint32_t tail = q_load_(&this->wire_tail_);
  while (tail != head) {
    this->parser_.feed(this->wire_ring_[tail]);
    tail = (tail + 1) % WIRE_RING_N;
  }
  q_store_(&this->wire_tail_, tail);
}

void NibeBus::drain_tx_notices_() {
  uint32_t head = q_load_(&this->tx_notice_head_);
  uint32_t tail_idx = q_load_(&this->tx_notice_tail_);
  while (tail_idx != head) {
    const TxNotice& notice = this->tx_notices_[tail_idx % TX_NOTICE_N];
    char ts_tail[28];
    this->tail_(notice.ts, ts_tail, sizeof(ts_tail));
    switch (notice.kind) {
      case TXN_REPLY:
        this->ex_add_(notice.ts, EX_CTRL_TX, notice.byte, 0, nullptr, 0,
                      notice.byte == CTRL_ENQ);
        if (this->log_level_ >= 2)
          ESP_LOGI(TAG, "tx: %02X len=%u%s", notice.byte, notice.len, ts_tail);
        break;
      case TXN_FRAME: {
        // same bytes we put on the wire; the exchange line renders them, level
        // 2 adds the detail
        uint8_t frame_buf[TX_FRAME_MAX];
        uint8_t len =
            this->tx_log_len_ < TX_FRAME_MAX ? this->tx_log_len_ : TX_FRAME_MAX;
        for (uint8_t i = 0; i < len; i++)  // stack copy off the volatile mirror
          frame_buf[i] = this->tx_log_buf_[i];
        const bool framed = len >= 5 && frame_buf[0] == notice.byte;
        this->ex_add_(notice.ts, EX_FRAME_TX, notice.byte, this->my_addr_,
                      framed ? &frame_buf[4] : frame_buf,
                      framed ? frame_buf[3] : 0, false);
        if (this->log_level_ >= 2) {
          ESP_LOGI(TAG, "tx: %02X len=%u%s", notice.byte, notice.len, ts_tail);
          if (len >= 5 && frame_buf[0] == notice.byte) {
            char hex_str[3 * 32 + 1];
            hex_str[0] = 0;
            if (frame_buf[3] > 0 && frame_buf[3] <= 32)
              hex_(hex_str, sizeof(hex_str), &frame_buf[4], frame_buf[3]);
            ESP_LOGI(
                TAG,
                "  tx frame cmd=%02X sender=%02X%02X len=%u data=%s chk=%02X",
                frame_buf[0], frame_buf[1], frame_buf[2],
                (unsigned)frame_buf[3], hex_str, frame_buf[4 + frame_buf[3]]);
          }
        }
        if (notice.byte == CMD_ANNOUNCE) this->refill_queries_();
        break;
      }
      case TXN_FEED_DONE:
        if (this->log_level_ >= 2)
          ESP_LOGI(TAG, "tx feed done: gaps %lu-%lu us%s",
                   (unsigned long)this->paced_gap_min_,
                   (unsigned long)this->paced_gap_max_, ts_tail);
        break;
      case TXN_REFUSED:
        ESP_LOGW(TAG, "anomaly: tx refused (dropped, NOT retried)%s", ts_tail);
        break;
    }
    tail_idx = (tail_idx + 1) % TX_NOTICE_N;
  }
  q_store_(&this->tx_notice_tail_, tail_idx);
}

void NibeBus::on_poll(uint32_t ts, uint16_t addr) {
  this->ex_start_(ts, addr);  // a poll opens a transfer window
  // a poll to another node closes any pending register pairing (the answer
  // stays in its node's turn)
  this->observer_.on_poll(addr);
  char ts_tail[28];
  this->tail_(ts, ts_tail, sizeof(ts_tail));
  if (addr != this->my_addr_) {
    this->polls_other_++;
    if (this->log_level_ >= 2) ESP_LOGD(TAG, "poll %04X%s", addr, ts_tail);
    return;
  }
  this->polls_own_++;
  this->last_own_poll_ms_ = esphome::millis();  // loop-clock bookkeeping
  if (this->log_level_ >= 2) ESP_LOGD(TAG, "poll %04X (own)%s", addr, ts_tail);
  if (!this->emulating()) return;
  const uint8_t reply_ctrl = this->scheduler_.poll_reply(*this);
  // mute-turnaround: the reply tick fires the answer into the master's
  // listening window (+0.8-2.4 ms; protocol.md)
  this->arm_reply_(REPLY_CTRL, reply_ctrl, ts, POLL_REPLY_DELAY_US);
  // no self-close: the MASTER closes idle exchanges — our self-close collided
  // with its close and corrupted the bus
}

void NibeBus::on_ctrl(uint32_t ts, uint8_t byte, uint16_t slot_addr,
                      bool marked) {
  this->ex_add_(ts, EX_CTRL_RX, byte, slot_addr, nullptr, 0, marked);
  char ts_tail[28];
  this->tail_(ts, ts_tail, sizeof(ts_tail));
  if (this->log_level_ >= 2)
    ESP_LOGD(TAG, "ctrl %02X (slot %04X)%s", byte, slot_addr, ts_tail);
}

void NibeBus::on_gap(uint32_t ts, uint32_t gap_us) {
  char ts_tail[28];
  this->tail_(ts, ts_tail, sizeof(ts_tail));
  this->last_gap_us_ = gap_us > 0xFFFF ? 0xFFFF : gap_us;
  if (this->log_level_ >= 2)
    ESP_LOGD(TAG, "gap %lu us%s", (unsigned long)gap_us, ts_tail);
}

void NibeBus::on_len_rescue(uint32_t ts, uint8_t declared_len) {
  char ts_tail[28];
  this->tail_(ts, ts_tail, sizeof(ts_tail));
  if (this->log_level_ >= 2)
    ESP_LOGD(TAG, "frame len rescue: declared %u, one extra byte absorbed%s",
             declared_len, ts_tail);
}

void NibeBus::on_anomaly(uint32_t ts, uint8_t code) {
  char ts_tail[28];
  this->tail_(ts, ts_tail, sizeof(ts_tail));
  this->anomalies_++;
  const char* reason = "?";
  switch (code) {
    case AN_DESYNC_HUNT:
      reason = "checksum failed -> hunting ETX";
      break;
    case AN_FRAME_ABORT:
      reason = "frame len absurd";
      break;
    case AN_OWN_POLL_TIMEOUT:
      reason = "master stopped polling us";
      break;
    case AN_STRAY_CTRL:
      reason = "control byte/reply missing somewhere";
      break;
  }
  ESP_LOGW(TAG, "anomaly: %s%s", reason, ts_tail);
  if ((code == AN_DESYNC_HUNT || code == AN_FRAME_ABORT ||
       code == AN_STRAY_CTRL) &&
      this->bus_ != nullptr)
    this->bus_->debug_dump_recent();
}

void NibeBus::on_frame_bad(uint32_t ts, uint8_t cmd, uint16_t sender,
                           uint8_t len) {
  char ts_tail[28];
  this->tail_(ts, ts_tail, sizeof(ts_tail));
  ESP_LOGW(TAG, "BAD frame cmd=%02X sender=%04X len=%u%s", cmd, sender, len,
           ts_tail);
}

bool NibeBus::stage_answer_(uint8_t cmd, const uint8_t* data, size_t len) {
  uint8_t frame[TX_FRAME_MAX];
  const size_t frame_len =
      build_frame(frame, sizeof(frame), cmd, this->my_addr_, data, len);
  if (frame_len <= 1 || frame_len > sizeof(this->answer_buf_)) return false;
  for (size_t i = 0; i < frame_len; i++) this->answer_buf_[i] = frame[i];
  this->answer_len_ = (uint8_t)frame_len;
  __atomic_store_n(&this->answer_pending_, true, __ATOMIC_RELEASE);
  return true;
}

void NibeBus::clear_answer_() {
  __atomic_store_n(&this->answer_pending_, false, __ATOMIC_RELAXED);
}

void NibeBus::on_frame(uint32_t ts, uint8_t cmd, uint16_t sender,
                       const uint8_t* payload, uint8_t len, bool in_our_slot) {
  char ts_tail[28];
  this->tail_(ts, ts_tail, sizeof(ts_tail));
  const uint8_t clamped_len =
      len > FRAME_MAX_DATA ? (uint8_t)FRAME_MAX_DATA : len;
  const FrameView view{cmd, sender, payload, clamped_len};
  this->ex_add_(ts, EX_FRAME_RX, cmd, sender, payload, clamped_len, false);
  char payload_hex[3 * FRAME_MAX_DATA + 1];
  payload_hex[0] = 0;
  hex_(payload_hex, sizeof(payload_hex), payload, clamped_len);
  if (this->log_level_ >= 2) {
    ESP_LOGD(TAG, "frame cmd=%02X sender=%04X len=%u data=%s%s", cmd, sender,
             (unsigned)len, payload_hex, ts_tail);
    ESP_LOGD(TAG, "  intra-byte gap max: %lu us",
             (unsigned long)this->parser_.last_frame_gap_us());
  }

  // display rows ONLY in our own slot — a probe must not count the panel's rows
  // (dead-arms the pump)
  if (sender == ADDR_VVM300 && in_our_slot && cmd >= CMD_ROW_BASE &&
      cmd <= CMD_ROW_BASE + 3) {
    uint8_t row = cmd - CMD_ROW_BASE + 1;
    if (row >= 2) {  // rows 2..4: latin-1 text, NUL padded
      bool first_content = !this->screen_.any();
      std::string text = latin1_to_utf8(payload, clamped_len);
      this->screen_.set_row(row, text.c_str());
      if (first_content) {
        // the repeat phase ends at the FIRST content row (protocol.md "The
        // display slot")
        this->content_query_.disarm();  // queued requests pop at the next poll
        ESP_LOGI(TAG, "first content row (row %u) received: request pump off",
                 row);
      }
      if (this->screen_.complete() && this->log_level_ >= 2) {
        ESP_LOGI(TAG, "rows 2-4 received: display content complete");
      }
#ifdef USE_TEXT_SENSOR
      for (const auto& sink : this->row_sinks_)
        if (sink.row == row) sink.sensor->publish_state(this->screen_.row(row));
#endif
    } else {  // row 1: the frame carries more than the 3-byte strip — publish
              // the raw frame for decoding
      this->screen_.set_symbols(payload, clamped_len);
#ifdef USE_BINARY_SENSOR
      const uint32_t flags = this->screen_.symbol_flags();
      for (const auto& sink : this->symbol_sinks_)
        sink.sensor->publish_state((flags & sink.mask) != 0);
#endif
#ifdef USE_TEXT_SENSOR
      if (this->compressor_state_sink_ != nullptr) {
        char state_text[48];
        describe_symbol_state(this->screen_.symbol_flags(), state_text,
                              sizeof(state_text));
        this->compressor_state_sink_->publish_state(state_text);
      }
      for (const auto& sink : this->row_sinks_)
        if (sink.row == 1) sink.sensor->publish_state(payload_hex);
#endif
    }
  }

  BusObservation observation = this->observer_.observe(view);

  // F2025 sensor block: passive decode only, we are not part of that exchange
  // (commands.md)
  if (observation.f2025_sensor) {
#ifdef USE_TEXT_SENSOR
    for (const auto& sink : this->f2025_word_hex_sinks_) {
      int16_t raw = 0;
      if (observation.f2025_word(sink.first, &raw)) {
        char word_hex[8];
        snprintf(word_hex, sizeof(word_hex), "0x%04X", (unsigned)(uint16_t)raw);
        sink.second->publish_state(word_hex);
      }
    }
#endif
    if (this->log_level_ >= 1) {
      float celsius[5] = {};
      for (uint8_t i = 0; i < 5; i++) {
        int16_t raw = 0;
        if (observation.f2025_word(i, &raw))
          celsius[i] = celsius_from_tenths(raw);
      }
      ESP_LOGD(TAG, "F2025 sensor block (word0..4: %.1f %.1f %.1f %.1f %.1f)",
               celsius[0], celsius[1], celsius[2], celsius[3], celsius[4]);
    }
  }

#ifdef USE_SENSOR
  // generic F2025 answer register: u16/s16 LE at a byte offset, scaled
  // (commands.md)
  if (observation.f2025_frame) {
    for (const auto& sink : this->f2025_reg_sinks_) {
      if (sink.first.cmd != cmd) continue;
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
      if (sink.first == cmd) sink.second->publish_state(payload_hex);
  }
#endif

  // Passive 0x72 pairing stays at its original dispatch point, after entity
  // publication.
  this->observer_.observe_register(view, this->parser_.polled_addr(),
                                   observation);
  if (observation.register_answer)
    ESP_LOGI(TAG, "register 0x%02X answer: %s", observation.register_number,
             payload_hex);

  // -- our address emitting = panel traffic (physical panel, or our own frames
  // echoed) -- key frames: data[0] discriminates; data[1] is the relayed system
  // value (commands.md)
  if (sender == this->my_addr_ && cmd == CMD_KEY && len == 4 &&
      clamped_len >= 2 && payload[0] <= 4) {
    uint8_t key = payload[0];
    const char* name = KEY_NAMES[key];
    ESP_LOGI(TAG, "key frame: 0x%02X (%s)", key, name);
#ifdef USE_TEXT_SENSOR
    if (this->key_name_sink_ != nullptr)
      this->key_name_sink_->publish_state(name);
#endif
  }
  if (sender == this->my_addr_ && cmd == CMD_ANNOUNCE && len == 4 &&
      clamped_len >= 2 && payload[0] == 0x40) {
    ESP_LOGI(TAG, "display request frame from %04X (relay byte: %02X)", sender,
             payload[1]);
  }

  // 0x22 is the master->F2025 boot link check; announces are self-initiated
  // (hypotheses.md)
  if (this->emulating() && this->menu_reply_enabled_() &&
      sender == ADDR_VVM300 && in_our_slot && cmd == CMD_MENU2) {
    ESP_LOGI(TAG, "master 0x62 menu request: queueing reply");
    uint8_t data[1] = {0x0F};
    this->send(CMD_MENU2, data, 1, Repeat::NO);
  }

  // clock query: 7-byte BCD + day-of-week reply; opt-in — it sets the master's
  // clock (protocol.md)
  if (this->emulating() && this->clock_reply_enabled_() &&
      sender == ADDR_VVM300 && in_our_slot && cmd == CMD_CLOCK) {
#ifdef USE_TIME
    esphome::ESPTime current_time = this->time_source_ != nullptr
                                        ? this->time_source_->now()
                                        : esphome::ESPTime();
#else
    // no time platform: host epoch is real time, a bare ESP starts at 1970 —
    // is_valid() silences that
    esphome::ESPTime current_time =
        esphome::ESPTime::from_epoch_local(::time(nullptr));
#endif
    if (!current_time.is_valid()) {
      ESP_LOGW(TAG,
               "master 0xD4 clock query: our clock is not synced/valid — not "
               "answering");
    } else {
      uint8_t tail_byte =
          d4_tail_byte(this->d4_tail_, current_time.day_of_week);
      uint8_t data[7];
      encode_d4_clock(current_time.year, (uint8_t)current_time.month,
                      (uint8_t)current_time.day_of_month,
                      (uint8_t)current_time.hour, (uint8_t)current_time.minute,
                      (uint8_t)current_time.second, tail_byte, data);
      ESP_LOGI(TAG,
               "master 0xD4 clock query: queueing %02X %02X %02X %02X %02X "
               "%02X %02X "
               "(%04u-%02u-%02u %02u:%02u:%02u)",
               data[0], data[1], data[2], data[3], data[4], data[5], data[6],
               (unsigned)current_time.year, (unsigned)current_time.month,
               (unsigned)current_time.day_of_month, (unsigned)current_time.hour,
               (unsigned)current_time.minute, (unsigned)current_time.second);
      this->send(CMD_CLOCK, data, 7, Repeat::NO);
    }
  }

  // The master reads our register block (it sweeps 0x40..0xBF at startup).
  // Answer in-window the way the real panel does: the delayed reply becomes ENQ
  // and the grant delivers this frame.
  bool answered = false;
  if (in_our_slot && this->emulating() &&
      this->profile_.allow_register_answers && sender == ADDR_VVM300 &&
      cmd == CMD_REG_READ) {
    uint8_t reg = 0;
    uint8_t value = 0;
    if (parse_register_request(view, &reg) &&
        panel_register_value(reg, &value)) {
      uint8_t data[3] = {REG_PREFIX, reg, value};
      answered = this->stage_answer_(CMD_REG_READ, data, sizeof(data));
      if (answered && this->log_level_ >= 2)
        ESP_LOGD(TAG, "master read reg 0x%02X: answering 0x%02X", reg, value);
    }
  }
  // RE 10 temperature probe (hypotheses.md 7): a master 0x33 push gets an
  // in-window answer — the receipt slot ENQs and the grant delivers this report
  // frame (the register-read path). Both report paths share the empirical
  // LOWER-BRANCH encoder; invalid/out-of-range temperatures get no answer.
  if (!answered && in_our_slot && this->emulating() &&
      this->temperature_answer_enabled_() && sender == ADDR_VVM300 &&
      cmd == CMD_ONE_SHOT_33) {
    const Re10ReportState report = this->report_state_;
    uint8_t data[4];
    if (re10_encode_report(report.temp_tenths, report.id, report.setpoint_byte,
                           data)) {
      answered = this->stage_answer_(report.cmd, data, sizeof(data));
      if (answered)
        ESP_LOGI(TAG,
                 "master 0x33: answering cmd 0x%02X id 0x%02X temp %d tenths-C "
                 "data %02X %02X %02X %02X",
                 (unsigned)report.cmd, (unsigned)report.id,
                 (int)report.temp_tenths, data[0], data[1], data[2], data[3]);
    } else {
      ESP_LOGW(TAG,
               "master 0x33: temp %d tenths-C outside empirical lower range; "
               "no answer",
               (int)report.temp_tenths);
    }
  }
  if (in_our_slot && !answered)
    this->clear_answer_();  // no answer owed for this push

  // a valid frame in our slot is receipt-ACKed late, when quiet (>=
  // PUSH_ACK_DELAY_US; protocol.md)
  if (in_our_slot && this->emulating()) {
    uint8_t write_idx = this->push_ack_write_idx_;
    if ((uint8_t)(write_idx - this->push_ack_read_idx_) < 4) {
      this->push_acks_[write_idx % 4] = ts;
      this->push_ack_write_idx_ = (uint8_t)(write_idx + 1);
    } else {
      this->on_anomaly(ts, AN_STRAY_CTRL);  // more pushes than the panel would
                                            // queue receipts for
    }
  }
}

void NibeBus::emulator_push_ack_tick_() {
  // fire ONE aged push receipt per pass, only when the line is quiet
  // (protocol.md)
  if (!this->emulating() || this->bus_ == nullptr) return;
  uint8_t read_idx = this->push_ack_read_idx_;
  uint8_t write_idx = this->push_ack_write_idx_;
  if ((uint8_t)(write_idx - read_idx) == 0) return;
  if (this->bus_->rx_silence_us() <
      2500)  // mid-burst: never collide with the stream
    return;
  uint32_t now_us = (uint32_t)esphome::micros();
  uint32_t armed_at_us = this->push_acks_[read_idx % 4];
  if ((now_us - armed_at_us) < PUSH_ACK_DELAY_US)  // render lag not elapsed yet
    return;
  this->push_ack_read_idx_ =
      (uint8_t)(read_idx + 1);  // pop: refused sends still drop, never retried
  // a master register read is owed an answer: use the receipt slot to ENQ, the
  // grant delivers the frame
  const bool has_answer =
      __atomic_load_n(&this->answer_pending_, __ATOMIC_ACQUIRE);
  this->reply_to_poll_(now_us, has_answer ? CTRL_ENQ : CTRL_ACK);
}

void NibeBus::loop() {
  // wire facts -> parser -> handlers, all task-side (ADR-0001).
  // Our tx notices first, so an exchange line flushed while parsing already
  // includes them.
  this->drain_tx_notices_();
  this->parse_wire_();
  if (this->ex_open_ && esphome::millis() - this->ex_last_ms_ > 1000)
    this->ex_flush_();  // long silence: don't hold the last window

  // top up the request queue from loop too: row pushes produce no tx notice to
  // refill from
  this->refill_queries_();

  // mute-turnaround dispatch: device = the 125 us esp_timer tick; loop() is the
  // HOST tick only
  if (this->emulator_intent_ && this->bus_ != nullptr) {
#ifndef USE_ESP32
    this->feed_paced_(this->bus_->now_us());  // host builds: loop is the feeder
    this->fire_pending_reply_(
        this->bus_->now_us());  // host builds: loop is the sole firer
#endif
  }

  uint32_t now_ms = esphome::millis();

  // display emulator: trailing push receipts (protocol.md)
  this->emulator_push_ack_tick_();

#ifdef USE_BINARY_SENSOR
  if (this->polled_sink_ != nullptr) {
    uint32_t last_poll_ms = this->last_own_poll_ms_;
    bool fresh = last_poll_ms != 0 && (now_ms - last_poll_ms) < 5000;
    this->polled_sink_->publish_state(fresh);
  }
#endif

#ifdef USE_NIBE_DISPLAY_WEB
  // virtual display page LAST: rendering is loop-rate work, it never stalls
  // wire timing
  this->serve_display_web();
#endif

  // safety: a master that stopped polling must never receive stale frames
  // queued seconds ago
  if (this->emulating() && this->last_own_poll_ms_ != 0 &&
      now_ms - this->last_own_poll_ms_ > NO_POLL_TIMEOUT_S * 1000) {
    q_store_(&this->tx_queue_tail_, q_load_(&this->tx_queue_head_));
    ESP_LOGW(TAG, "no polls to %04X for %u s: outbound queue dropped",
             this->my_addr_, (unsigned)NO_POLL_TIMEOUT_S);
    this->on_anomaly(0, AN_OWN_POLL_TIMEOUT);
    this->last_own_poll_ms_ = now_ms;  // re-arm
  }

  if (this->next_summary_ms_ == 0 || now_ms >= this->next_summary_ms_) {
    this->next_summary_ms_ = now_ms + 10000;
    const auto stats =
        this->bus_ != nullptr ? this->bus_->stats() : rs485_bus::BusStats{};
    {
      // stack copies: the summary log hit an xtensa GCC ICE with 11 direct
      // volatile args
      const unsigned frames_ok = this->parser_.frames_ok(),
                     frames_bad = this->parser_.frames_bad(),
                     own_polls = this->polls_own_,
                     other_polls = this->polls_other_,
                     tx_sent_count = this->tx_sent_,
                     tx_refused_count = this->tx_refused_,
                     reply_drop_count = this->reply_drops_,
                     echo_filtered_count = this->echo_filtered_,
                     anomaly_count = this->anomalies_,
                     wire_overflow_count = this->wire_overflow_;
      ESP_LOGI(TAG,
               "bus: frames ok=%u bad=%u polls_own=%u other=%u tx=%u txref=%u "
               "replydrop=%u gaps=%u echoes=%u anomalies=%u wire_drop=%u",
               frames_ok, frames_bad, own_polls, other_polls, tx_sent_count,
               tx_refused_count, reply_drop_count, (unsigned)stats.gaps,
               echo_filtered_count, anomaly_count, wire_overflow_count);
      // transport health: framing and parity errors are the corruption signals
      // we keep
      ESP_LOGI(TAG,
               "bus health: frm_err=%u par_err=%u gl=%u min_rx_delta=%lu us",
               (unsigned)stats.frm_errs, (unsigned)stats.par_errs,
               (unsigned)stats.glitches,
               (unsigned long)(stats.min_rx_delta_us == ~0u
                                   ? 0
                                   : stats.min_rx_delta_us));
    }
#ifdef USE_SENSOR
    for (const auto& sink : this->counter_sinks_) {
      auto* sensor_ptr = sink.second;
      switch (sink.first) {
        case 0:
          sensor_ptr->publish_state(this->parser_.frames_ok());
          break;
        case 1:
          sensor_ptr->publish_state(this->parser_.frames_bad());
          break;
        case 2:
          sensor_ptr->publish_state(this->polls_own_);
          break;
        case 3:
          sensor_ptr->publish_state(this->polls_other_);
          break;
        case 4:
          sensor_ptr->publish_state(this->tx_sent_);
          break;
        case 5:
          sensor_ptr->publish_state(this->anomalies_);
          break;
        case 6:
          sensor_ptr->publish_state(this->echo_filtered_);
          break;
        case 7:
          sensor_ptr->publish_state(this->wire_overflow_);
          break;
        case 8:
          sensor_ptr->publish_state(
              this->bus_ != nullptr ? this->bus_->stats().par_errs : 0);
          break;
        case 9:
          sensor_ptr->publish_state(
              this->bus_ != nullptr ? this->bus_->stats().frm_errs : 0);
          break;
      }
    }
    if (this->gap_sink_ != nullptr)
      this->gap_sink_->publish_state(this->last_gap_us_ / 1000.0f);
#endif
  }
}

void NibeBus::dump_config() {
  ESP_LOGCONFIG(TAG, "NibeBus:");
  ESP_LOGCONFIG(TAG, "  profile: %s, role: %s, address: %04X",
                this->profile_.name, this->role_name(), this->my_addr_);
  ESP_LOGCONFIG(TAG,
                "  rows 2/3/4 seen: %d/%d/%d, request pump: %s, menu_reply: %s",
                this->screen_.seen(2) ? 1 : 0, this->screen_.seen(3) ? 1 : 0,
                this->screen_.seen(4) ? 1 : 0,
                this->content_query_.active() ? "ON" : "OFF",
                this->menu_reply_enabled_() ? "ON" : "OFF");
  ESP_LOGCONFIG(TAG, "  key/knob controls: %s",
                this->key_controls_enabled_() ? "ON" : "off");
  if (this->bus_ != nullptr)
    ESP_LOGCONFIG(TAG,
                  "  9-bit line: TX marks ENQ 1 / data 0; RX carries the slot "
                  "as a per-byte fact");
  {
    char units[96] = "";
    for (size_t i = 0; i < this->scheduler_.count(); i++) {
      if (i > 0) strlcat(units, ", ", sizeof(units));
      strlcat(units, this->scheduler_.at(i)->name(), sizeof(units));
    }
    ESP_LOGCONFIG(TAG, "  outbound units: %s", units);
  }
  ESP_LOGCONFIG(
      TAG,
      "  engine timings: poll_reply %lu us, grant_frame %lu us, tx_byte_gap "
      "%lu us, "
      "frame_close %lu us, push_ack %lu us, reply_drops %lu",
      (unsigned long)POLL_REPLY_DELAY_US, (unsigned long)GRANT_FRAME_DELAY_US,
      (unsigned long)TX_BYTE_GAP_US, (unsigned long)FRAME_CLOSE_DELAY_US,
      (unsigned long)PUSH_ACK_DELAY_US, (unsigned long)this->reply_drops_);
  ESP_LOGCONFIG(
      TAG, "  announce governor: burst %u, breath %u (policy; hypotheses.md 1)",
      (unsigned)ANNOUNCE_BURST, (unsigned)ANNOUNCE_BREATH);
  ESP_LOGCONFIG(
      TAG,
      "  0xD4 clock answer: %s, tail 0x%02X (0=auto: day-of-week, Sunday=1; "
      "answers only when the clock is valid)",
      this->clock_reply_enabled_() ? "ENABLED" : "off",
      (unsigned)this->d4_tail_);
  ESP_LOGCONFIG(TAG,
                "  0x33 temp report: %s, cmd 0x%02X id 0x%02X setpoint 0x%02X "
                "temp %d tenths-C",
                this->temperature_answer_enabled_() ? "ENABLED" : "off",
                (unsigned)this->report_state_.cmd,
                (unsigned)this->report_state_.id,
                (unsigned)this->report_state_.setpoint_byte,
                (int)this->report_state_.temp_tenths);
  ESP_LOGCONFIG(TAG,
                "  probe volunteer: %s, period %u ms (no-key delivery path, "
                "hypotheses.md 7)",
                this->probe_report_query_.enabled() ? "ENABLED" : "off",
                (unsigned)this->probe_report_query_.period_ms());
}

#ifdef USE_SWITCH
void NibeSwitch::write_state(bool state) {
  this->hub_->set_armed(state);
  if (state) {
    // arming starts a fresh request cycle: the master re-detects us within one
    // backoff poll (protocol.md)
    this->hub_->trigger_announce();
  }
  this->publish_state(state);
}
#endif  // USE_SWITCH

#ifdef USE_BUTTON
void NibeButton::press_action() {
  if (this->state_query_) {
    this->hub_->queue_state_query();
  } else if (this->read_register_) {
    this->hub_->queue_register_read();  // target pinned by the register-address
                                        // number
  } else if (this->announce_) {
    this->hub_->trigger_announce();
  } else {
    this->hub_->queue_key(this->key_);
  }
}
#endif  // USE_BUTTON

uint8_t NibeBus::set_knob_placement(uint8_t position) {
  if (!this->key_controls_enabled_()) {
    ESP_LOGW(TAG, "profile %s has knob control disabled", this->profile_.name);
    return this->screen_.knob();
  }
  const uint8_t bounded_position =
      clamp_knob_placement(this->profile_, position);
  if (bounded_position != position) {
    ESP_LOGW(TAG, "knob placement %u outside %u..%u; applying %u",
             (unsigned)position, (unsigned)this->profile_.knob_min,
             (unsigned)this->profile_.knob_max, (unsigned)bounded_position);
  }
  const bool placement_changed = bounded_position != this->screen_.knob();
  this->screen_.set_knob(bounded_position);
  if (this->profile_.allow_temperature_report) {
    // request_byte() reads this same state for RE 10 content/key/report frames.
    this->report_state_.set_setpoint_byte(bounded_position);
    if (!placement_changed)
      return this->screen_.knob();  // duplicate room-unit knob frames can win
  }
  // Panel behavior is unchanged: every explicit placement queues an event.
  // queue_key_number applies the independent emulator/arm gate.
  this->queue_key_number(KEY_KNOB, bounded_position);
  return this->screen_.knob();
}

#ifdef USE_NUMBER
void NibeKnobNumber::setup() {
  this->publish_state(this->hub_->knob_placement());
}

void NibeKnobNumber::control(float value) {
  const float min_value = this->traits.get_min_value();
  const float max_value = this->traits.get_max_value();
  value =
      value < min_value ? min_value : (value > max_value ? max_value : value);
  uint8_t placement = (uint8_t)(long)lroundf(value);
  const uint8_t applied_position = this->hub_->set_knob_placement(placement);
  // Optimistic echo of the policy-clamped value; the master has no readback.
  this->publish_state((float)applied_position);
}

void NibeRegisterNumber::setup() {
  this->publish_state(0.0f);  // probe register 0 until the user picks one
}

void NibeRegisterNumber::control(float value) {
  const float min_value = this->traits.get_min_value();
  const float max_value = this->traits.get_max_value();
  value =
      value < min_value ? min_value : (value > max_value ? max_value : value);
  uint8_t reg = (uint8_t)(long)lroundf(value);
  this->hub_->set_register_address(reg);
  this->publish_state(
      (float)reg);  // local record; no bus traffic until the read button
}

void NibeProbeNumber::setup() {
  this->publish_state(this->hub_->get_probe_temp_tenths() / 10.0f);
}

void NibeProbeNumber::control(float value) {
  const float min_value = this->traits.get_min_value();
  const float max_value = this->traits.get_max_value();
  value =
      value < min_value ? min_value : (value > max_value ? max_value : value);
  const int16_t tenths = (int16_t)lroundf(value * 10.0f);
  this->hub_->set_probe_temp_tenths(tenths);
  this->publish_state(tenths / 10.0f);
}
#endif  // USE_NUMBER

}  // namespace esphome::nibe

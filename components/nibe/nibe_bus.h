#pragma once

#include <stdint.h>
#include <string>
#include <vector>

#include "esphome/components/rs485_bus/rs485_bus.h"
#include "esphome/core/component.h"
#include "esphome/core/log.h"
#include "nibe_codec.h"
#include "nibe_frame.h"
#include "nibe_observer.h"
#include "nibe_profile.h"
#include "nibe_queries.h"
#include "nibe_screen.h"
#include "nibe_wire.h"

#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_BUTTON
#include "esphome/components/button/button.h"
#endif
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif
#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#endif
#ifdef USE_ESP32
#include "esp_timer.h"
#endif
#ifdef USE_NIBE_DISPLAY_WEB
#include "nibe_display_web.h"
#endif
#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#endif

namespace esphome::nibe {

class NibeBus;  // defined below; NibeButton references it

#ifdef USE_NUMBER
/// Selected-node knob number: panel value is the placement (u8 0-255); RE 10
/// value is the room-setpoint byte. control() queues the profile's captured
/// cmd-0x40 knob grammar via queue_key_number() (docs/commands.md).
class NibeKnobNumber : public number::Number, public Component {
 public:
  void setup() override;
  void control(float value) override;
  void set_hub(NibeBus* hub) { this->hub_ = hub; }

 protected:
  NibeBus* hub_{nullptr};
};

/// Register-address number: pins the 0x72 probe target on the hub; control()
/// only records it.
class NibeRegisterNumber : public number::Number, public Component {
 public:
  void setup() override;
  void control(float value) override;
  void set_hub(NibeBus* hub) { this->hub_ = hub; }

 protected:
  NibeBus* hub_{nullptr};
};

/// Room-unit temperature number (RE 10, hypotheses.md 7). control() records
/// integer tenths on the hub; the selected report query performs all encoding
/// and wire traffic.
class NibeProbeNumber : public number::Number, public Component {
 public:
  void setup() override;
  void control(float value) override;
  void set_hub(NibeBus* hub) { this->hub_ = hub; }

 protected:
  NibeBus* hub_{nullptr};
};
#endif

#ifdef USE_SWITCH
/// Arm/off gate for the emulator: booting passive, on = start the role, off =
/// kill switch.
class NibeSwitch : public switch_::Switch, public Component {
 public:
  void set_hub(NibeBus* hub) { this->hub_ = hub; }

 protected:
  void write_state(
      bool state) override;  // defined out-of-line (NibeBus is incomplete here)

  NibeBus* hub_{nullptr};
};
#endif  // USE_SWITCH

/// Button entity that pushes a key frame (or re-announces) through the hub.
#ifdef USE_BUTTON

class NibeButton : public button::Button, public Component {
 public:
  void set_hub(NibeBus* hub) { this->hub_ = hub; }
  void set_key(uint8_t key) {
    this->key_ = key;
    this->announce_ = false;
  }
  void set_announce() { this->announce_ = true; }
  void set_read_register() { this->read_register_ = true; }
  void set_state_query() { this->state_query_ = true; }

 protected:
  void press_action() override;

  uint8_t key_{0};
  bool announce_{false};
  bool read_register_{false};
  bool state_query_{false};
  NibeBus* hub_{nullptr};
};
#endif

/// Fixed allocations, all in DRAM (ISR-visible).
static constexpr size_t TX_QUEUE_N =
    8;  // pending frames deliverable on our polls
static constexpr size_t TX_FRAME_MAX = 64;  // engine frame bytes incl. ETX
static constexpr size_t WIRE_RING_N =
    512;                                  // captured bytes between loop passes
static constexpr size_t TX_NOTICE_N = 8;  // ISR->task tx-log notifications

/// Nibe legacy-bus engine: the transport hooks run in the ISR and only capture
/// bytes, track wire mechanics (poll pair, grant, close, frame boundaries) and
/// emit scheduled replies (ADR-0001). The frame parser and every decode run in
/// loop(), over the wire ring.
// ---------------------------------------------------------------------------
// Wire-measured engine timings — the facts live in docs/protocol.md:
//   POLL_REPLY_DELAY_US   masters never hear byte-instant replies; 2400 us
//   earns grants GRANT_FRAME_DELAY_US  digestible frames start ~+160 us after
//   the grant TX_BYTE_GAP_US        native nodes pace bytes (110-285 us idle,
//   ~650 us/byte) FRAME_CLOSE_DELAY_US  sender-closes: our ETX ~+670 us after
//   the master receipt PUSH_ACK_DELAY_US     pushes are receipt-ACKed at ~15.4
//   ms; earlier unproven ANNOUNCE_BURST/BREATH 2 ENQ polls then 2 bare ACKs —
//   emulator policy,
//                          not a wire fact (hypotheses.md 1; constants in
//                          nibe_queries.h)
//   NO_POLL_TIMEOUT_S     safety: drop the outbound queue when our polls stop
static constexpr uint32_t POLL_REPLY_DELAY_US = 2400;
static constexpr uint32_t GRANT_FRAME_DELAY_US = 160;
static constexpr uint32_t TX_BYTE_GAP_US = 180;
static constexpr uint32_t FRAME_CLOSE_DELAY_US = 670;
static constexpr uint32_t PUSH_ACK_DELAY_US = 15400;
static constexpr uint32_t NO_POLL_TIMEOUT_S = 30;

class NibeBus : public Component, public ExchangeSink, public QueryContext {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  void set_emulator_role(bool on) { this->emulator_intent_ = on; }
  /// runtime arm/off gate (switch entity); the ISR paths check emulating()
  void set_armed(bool armed) { this->armed_ = armed; }
  /// emulator intent AND a transmit-capable transport AND the arm switch —
  /// never one alone (called from the ISR: keep it IRAM-safe and inline)
  bool IRAM_ATTR emulating() const {
    return this->emulator_intent_ && this->armed_ && this->transmit_capable_();
  }
  /// Panel cmd-0x40 data[1]: a relaid system value with no protocol meaning
  /// (commands.md). On the RE 10 this aliases the report setpoint, which is
  /// the shared data[1] source for content requests, keys and reports.
  void set_request_byte(uint8_t value);
  /// Key/knob input is a separate opt-in from register/menu-state experiments.
  void set_key_controls(bool enable) {
    this->key_controls_ = resolve_key_controls(this->profile_, enable);
  }
  void set_bus(rs485_bus::RS485Bus* bus) { this->bus_ = bus; }
  const NodeProfile& profile() const { return this->profile_; }
  void set_menu_reply(bool enable) {
    this->menu_reply_ = resolve_menu_reply(this->profile_, enable);
  }
#ifdef USE_TIME
  /// D4 clock reply source: answering a 0xD4 sets the SYSTEM CLOCK — opt-in,
  /// silenced unless synced/valid.
  void set_time_source(time::RealTimeClock* clock) {
    this->time_source_ = clock;
  }
#endif
  void set_d4_reply(bool enable) {
    this->d4_reply_ = resolve_clock_reply(this->profile_, enable);
  }
  /// tail byte of the D4 clock answer (0 = auto: day-of-week; see
  /// hypotheses.md)
  void set_d4_tail(uint8_t tail) { this->d4_tail_ = tail; }
#ifdef USE_NIBE_DISPLAY_WEB
  /// Virtual-display web page: port 0 disables; served from loop() so rendering
  /// never touches wire timing.
  void set_display_web_port(uint16_t port) {
    this->display_web_.set_port(port);
  }
  void serve_display_web();
#endif
  /// Apply the selected firmware's knob policy and return the stored byte.
  /// Panel placement is 0-255 (127 vertical); RE 10 is the room setpoint and
  /// its knob frame also carries the measured count.
  uint8_t set_knob_placement(uint8_t position);
  uint8_t knob_placement() const { return this->screen_.knob(); }
  /// 0 = summary only, 1 = one line per exchange + semantic events (default), 2
  /// = + per-event wire detail
  void set_log_level(int level) { this->log_level_ = level; }

  /// Python glue: attach this engine to an rs485_bus (must run before bus
  /// setup).
  void attach_to(rs485_bus::RS485Bus* bus) {
    this->bus_ = bus;
    bus->attach_engine(this,
                       rs485_bus::EngineHooks{&NibeBus::rx_byte_trampoline_,
                                              &NibeBus::gap_trampoline_,
                                              &NibeBus::tx_done_trampoline_});
  }

  // ---- task-side entity plumbing ------------------------------------------

#ifdef USE_TEXT_SENSOR
  void attach_row_sensor(uint8_t row, text_sensor::TextSensor* sink) {
    this->row_sinks_.push_back({row, sink});
  }
  void attach_key_name(text_sensor::TextSensor* sink) {
    this->key_name_sink_ = sink;
  }
  /// Decoded row-1 state ("running / fan A", "off", ...) from
  /// nibe_codec::describe_symbol_state.
  void attach_compressor_state(text_sensor::TextSensor* sink) {
    this->compressor_state_sink_ = sink;
  }
  /// Raw 16-bit sensor-block word as hex ("0x3400") — for non-thermal words
  /// that /10-°C rendering cannot carry.
  void attach_f2025_word_hex(uint8_t word_index,
                             text_sensor::TextSensor* sink) {
    this->f2025_word_hex_sinks_.push_back({word_index, sink});
  }
  /// Raw data bytes (hex) of the F2025's answer to cmd N — delivered to the
  /// decoding watch.
  void attach_f2025_frame_hex(uint8_t cmd, text_sensor::TextSensor* sink) {
    this->f2025_frame_hex_sinks_.push_back({cmd, sink});
  }
#endif
#ifdef USE_SENSOR
  void attach_counter(uint8_t counter_index, sensor::Sensor* sink) {
    this->counter_sinks_.push_back({counter_index, sink});
  }
  /// Generic F2025 register: u16/s16 LE at byte `offset` of cmd's answer, times
  /// `scale` (docs/commands.md).
  struct F2025RegSpec {
    uint8_t cmd;
    uint8_t offset;
    float scale;
    bool is_signed;
  };
  void attach_f2025_register(uint8_t cmd, uint8_t offset, float scale,
                             bool is_signed, sensor::Sensor* sink) {
    this->f2025_reg_sinks_.push_back(
        {F2025RegSpec{cmd, offset, scale, is_signed}, sink});
  }
  void attach_gap_sensor(sensor::Sensor* sink) { this->gap_sink_ = sink; }
#endif
#ifdef USE_BINARY_SENSOR
  void attach_polled(binary_sensor::BinarySensor* sink) {
    this->polled_sink_ = sink;
  }
  /// A decoded row-1 annunciator: `mask` selects the SymbolFlag bit(s) this
  /// entity publishes.
  void attach_symbol(binary_sensor::BinarySensor* sink, uint32_t mask) {
    this->symbol_sinks_.push_back({mask, sink});
  }
#endif

  /// Queue a key press frame for delivery on our next poll (emulator only).
  bool queue_key(uint8_t key);
  /// Same, with an explicit cmd-40 data[1]. Panel knobs use
  /// `[KEY_KNOB, placement, 0, 0]`; RE 10 knobs include the measured count.
  bool queue_key_number(uint8_t key, uint8_t value);
  /// Pin the probe register for the read button (number entity, task side).
  void set_register_address(uint8_t address) {
    this->register_address_ = address;
  }
  /// RE 10 temperature report (hypotheses.md 7): config-time enable; the arm
  /// switch still gates TX.
  void set_temp_probe(bool on) {
    this->temp_probe_ = resolve_temperature_report(this->profile_, on);
  }
  /// RE 10 report-owned fields. The setpoint is also the room unit's data[1]
  /// source for content requests and key frames; panel state stays independent.
  void set_report_setpoint_byte(uint8_t value);
  /// Task-side HA/config update. A real change increments the version read by
  /// the report query.
  void set_probe_temp_tenths(int16_t tenths) {
    if (!this->profile_.allow_temperature_report ||
        this->report_state_.temp_tenths == tenths)
      return;
    this->report_state_.temp_tenths = tenths;
    this->report_state_.temp_version++;
  }
  int16_t get_probe_temp_tenths() const {
    return this->profile_.allow_temperature_report
               ? this->report_state_.temp_tenths
               : 0;
  }
  /// Volunteer the report frame on granted polls, period-gated (hypotheses.md
  /// 7): the no-key delivery path — keys navigate the master's menu, this
  /// leaves the room screen current so its ~7 s repaints render each report.
  /// Arm switch still gates TX.
  void set_probe_volunteer(bool on, uint32_t period_ms) {
    this->probe_report_query_.set_enabled(
        resolve_temperature_report(this->profile_, on));
    this->probe_report_query_.set_period_ms(period_ms);
  }
  /// Queue a register read — cmd 0x72, data `05 <reg>`, delivered on our next
  /// granted poll (emulator only).
  bool queue_register_read();
  /// Queue the 0x32 menu/state query, empty payload (emulator only; the outcome
  /// is the experiment).
  bool queue_state_query();
  /// Refill the repeatable queue while the request phase is live.
  void refill_queries_();
  /// Re-announce: clears the rows latch and re-arms the request pump (arm
  /// switch or Re-announce button).
  bool trigger_announce();

  uint16_t get_address() const { return this->my_addr_; }
  /// what this build is: a sniffer, or an emulator that is transmitting, armed,
  /// or unable to
  const char* role_name() const {
    if (!this->emulator_intent_) return "sniffer";
    if (!this->transmit_capable_()) return "emulator (transport passive)";
    return this->armed_ ? "emulator" : "emulator (unarmed)";
  }

 protected:
  /// Only the generated profile classes construct the shared engine; address
  /// and identity are fixed.
  explicit NibeBus(const NodeProfile& profile)
      : profile_(profile), my_addr_(profile.address) {
    this->parser_.set_address(profile.address);
  }

  /// the transport may drive the line (config `active: true`, resolved in the
  /// transport's setup)
  bool IRAM_ATTR transmit_capable_() const {
    return this->bus_ != nullptr && this->bus_->bus_active();
  }

  // Task-side resolved policy only; none of these helpers is ISR-reachable.
  bool key_controls_enabled_() const {
    return resolve_key_controls(this->profile_, this->key_controls_);
  }
  bool menu_reply_enabled_() const {
    return resolve_menu_reply(this->profile_, this->menu_reply_);
  }
  bool clock_reply_enabled_() const {
    return resolve_clock_reply(this->profile_, this->d4_reply_);
  }
  bool temperature_answer_enabled_() const {
    return resolve_temperature_report(this->profile_, this->temp_probe_);
  }

  // ---- queries (task side): the engine as a QueryContext
  // ----------------------
  bool send(uint8_t cmd, const uint8_t* data, size_t len,
            Repeat repeat) override;
  /// Queue a complete frame (cmd..checksum) verbatim — the web raw-frame
  /// experiment path, armed-only.
  bool queue_raw_(const uint8_t* frame, size_t len);
  bool queue_built_(const uint8_t* frame, size_t len, bool repeatable);
  bool content_complete() override { return this->screen_.any(); }
  bool queue_empty() override;
  bool queue_has_once() override;
  uint32_t queue_used() override;
  uint8_t request_byte() const override {
    return this->profile_.allow_temperature_report
               ? this->report_state_.setpoint_byte
               : this->request_byte_;
  }
  Re10ReportState re10_report() const override { return this->report_state_; }
  /// queue tail after skipping expired repeatables (the peek the poll policy
  /// uses)
  uint32_t live_tail_();

  // ---- engine (ISR-safe) side ----------------------------------------------
  static void IRAM_ATTR rx_byte_trampoline_(void* ctx, uint8_t byte,
                                            uint32_t ts, uint8_t flags) {
    static_cast<NibeBus*>(ctx)->rx_byte_(byte, ts, flags);
  }
  static void IRAM_ATTR gap_trampoline_(void* ctx, uint32_t ts) {
    static_cast<NibeBus*>(ctx)->gap_(ts);
  }
  static void IRAM_ATTR tx_done_trampoline_(void* ctx, uint32_t ts) {
    static_cast<NibeBus*>(ctx)->tx_done_(ts);
  }

  void rx_byte_(uint8_t byte, uint32_t ts, uint8_t flags);
  void gap_(uint32_t ts);
  void tx_done_(uint32_t ts) {}

  // answer to a master register read: the delayed reply becomes ENQ and this
  // frame rides the grant
  volatile uint8_t answer_buf_[TX_FRAME_MAX];
  volatile uint8_t answer_len_{0};
  volatile bool answer_pending_{false};
  /// Task-side answer production; the ISR only reads the published slot in
  /// deliver_frame_().
  bool stage_answer_(uint8_t cmd, const uint8_t* data, size_t len);
  void clear_answer_();

  bool IRAM_ATTR start_paced_(const uint8_t* frame, uint8_t len, uint32_t ts);
  bool IRAM_ATTR reply_to_poll_(
      uint32_t ts, uint8_t ctrl_byte);  // one control byte as our poll reply
  bool IRAM_ATTR
  deliver_frame_(uint32_t ts);  // frame + ETX from the queue head
  /// Wire mechanics only (ISR): poll pair, grant, close, frame boundaries —
  /// never checksums or meaning.
  void IRAM_ATTR track_byte_(uint8_t byte, uint32_t ts, bool marked);
  void IRAM_ATTR push_wire_(uint8_t byte, uint32_t ts, uint8_t flags);
  void IRAM_ATTR push_wire_gap_(uint32_t ts);
  void IRAM_ATTR push_tx_notice_(uint32_t ts, uint8_t kind, uint8_t byte,
                                 uint8_t len);
  /// Task side: drain the wire ring through the parser, and the tx notices into
  /// the log.
  void parse_wire_();
  void drain_tx_notices_();
  void tail_(uint32_t ts, char* out, size_t cap);
  void on_poll(uint32_t ts, uint16_t addr) override;
  void on_ctrl(uint32_t ts, uint8_t byte, uint16_t slot_addr,
               bool marked) override;
  void on_frame(uint32_t ts, uint8_t cmd, uint16_t sender,
                const uint8_t* payload, uint8_t len, bool in_our_slot) override;
  void on_frame_bad(uint32_t ts, uint8_t cmd, uint16_t sender,
                    uint8_t len) override;
  void on_anomaly(uint32_t ts, uint8_t code) override;
  void on_gap(uint32_t ts, uint32_t gap_us) override;
  void on_len_rescue(uint32_t ts, uint8_t declared_len) override;

#ifdef USE_ESP32
  /// 125 us esp_timer tick (IRAM callback, esp_timer task): paced frame feeding
  /// + delayed replies (protocol.md).
  static void IRAM_ATTR poll_reply_tick_(void* arg);
  esp_timer_handle_t reply_timer_{nullptr};
#endif
  /// fires aged push receipts when the line is quiet (loop context)
  void emulator_push_ack_tick_();

  /// ISR tracker: just enough structure to answer polls and arm grants. The
  /// full parse is task-side.
  enum WireState : uint8_t {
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
  WireState wire_state_{WS_BOUNDARY};
  uint8_t poll_hi_byte_{0};
  uint8_t hdr_bytes_remaining_{0};
  uint16_t body_bytes_remaining_{0};

  const NodeProfile profile_;
  bool emulator_intent_{false};  // config intent: this build impersonates the
                                 // selected node profile
  volatile bool armed_{false};   // staged: only the arm switch (or switchless
                                // host builds, armed in setup()) can raise this
  uint16_t my_addr_;
  rs485_bus::RS485Bus* bus_{nullptr};
  bool key_controls_{false};
  bool menu_reply_{false};
  int log_level_{1};

  // Push receipts: a loop-only ring — the parser arms, emulator_push_ack_tick_
  // fires.
  volatile uint32_t push_acks_[4];  // arm timestamps, µs, indexed wr/rd % 4
  volatile uint8_t push_ack_write_idx_{0};
  volatile uint8_t push_ack_read_idx_{0};
  uint8_t request_byte_{0x88};  // panel-only relaid system value
  uint8_t register_address_{
      0};  // probe target pinned by the register-address number

  // RE 10 report state is owned here, separately from the panel request/key
  // relay byte. The count is encoded from integer tenths by the empirical
  // LOWER-BRANCH inverse in nibe_codec.
  bool temp_probe_{false};
  Re10ReportState report_state_;

  // Delayed replies (mute-turnaround): armed in the RX ISR; fired by the tick
  // (device) or loop (host).
  static constexpr uint8_t REPLY_NONE = 0, REPLY_CTRL = 1, REPLY_FRAME = 2;
  volatile uint32_t reply_fire_at_us_{
      0};  // 0 = nothing pending (µs since boot)
  volatile uint8_t reply_kind_{REPLY_NONE};
  volatile uint8_t reply_ctrl_byte_{0};  // REPLY_CTRL: the byte to transmit
  volatile uint32_t reply_delay_us_{
      2400};                // the window this reply was armed with
  bool close_owed_{false};  // our delivered frame is awaiting its receipt&close
  volatile uint32_t reply_drops_{0};  // line spoke inside the turnaround window

  void IRAM_ATTR arm_reply_(uint8_t kind, uint8_t ctrl_byte, uint32_t ts,
                            uint32_t delay_us);
  void IRAM_ATTR fire_pending_reply_(uint32_t now_us);
  void IRAM_ATTR feed_paced_(
      uint32_t now_us);  // one byte per cadence step while a frame is in flight
  // Pops expired announce-requests at fire entry: tx_queue_tail_ stays
  // single-writer (tick/loop, never the UART ISR).
  void IRAM_ATTR purge_stale_requests_();

  // Paced frame delivery: one feeding context per build (tick on device, loop
  // on host) — never both.
  volatile uint8_t paced_buf_[TX_FRAME_MAX];
  volatile uint8_t paced_len_{0};
  volatile uint8_t paced_pos_{0};
  volatile uint32_t paced_start_us_{0};
  volatile uint32_t paced_prev_feed_us_{0};
  volatile uint32_t paced_gap_min_{0};
  volatile uint32_t paced_gap_max_{0};
  // task-side mirror of the last armed frame for the same-format tx log
  volatile uint8_t tx_log_buf_[TX_FRAME_MAX];
  volatile uint8_t tx_log_len_{0};

  // own reply bookkeeping (echo discrimination)
  uint8_t last_reply_byte_{0};
  volatile bool heard_since_tx_{
      true};  // ISR: the first byte after our reply may be its echo
  bool slot_ours_{false};  // true while inside an exchange for our address
  bool enq_pending_{
      false};  // we ENQed; the next master ACK (06) is our grant, even
               // across a gap — but any poll pair in between revokes it
  volatile uint32_t last_reply_ts_us_{0};
  uint32_t byte_us_{521};  // 10 bit-times at 19200

  // frames queued for delivery on our polls (task produces, ISR consumes)
  struct PendingTx {
    uint8_t len;
    bool repeatable;  // a request the engine may expire once content arrives
    uint8_t buf[TX_FRAME_MAX - 1];
  };
  PendingTx tx_queue_[TX_QUEUE_N];
  volatile uint32_t tx_queue_head_{0}, tx_queue_tail_{0};

  // wire ring: captured bytes (ISR produces, loop parses) — replaces the event
  // ring + arena
  WireRecord wire_ring_[WIRE_RING_N];
  volatile uint32_t wire_head_{0}, wire_tail_{0};
  volatile uint32_t wire_overflow_{0};
  volatile bool wire_lost_{false};  // ISR dropped bytes: the parser must resync

  // tx notices: ISR emits, loop logs (the wire itself is already recorded by
  // the transport)
  enum TxNoticeKind : uint8_t {
    TXN_REPLY = 1,
    TXN_FRAME,
    TXN_FEED_DONE,
    TXN_REFUSED
  };
  struct TxNotice {
    uint32_t ts;
    uint8_t kind;
    uint8_t byte;
    uint8_t len;
  };
  TxNotice tx_notices_[TX_NOTICE_N];
  volatile uint32_t tx_notice_head_{0}, tx_notice_tail_{0};

  ExchangeParser parser_;

  // outbound commands as units (ADR-0003); the scheduler owns repeat policy and
  // the poll reply
  ContentRequestQuery content_query_;
  KeyQuery key_query_;
  RegisterQuery register_query_;
  MenuStateQuery menu_state_query_;
  ProbeReportQuery probe_report_query_;
  QueryScheduler scheduler_;

  // ---- exchange log (task side): one line per transfer window ----
  static constexpr size_t EX_LOG_N = 16;
  static constexpr size_t EX_LOG_DATA = 24;
  enum ExKind : uint8_t { EX_CTRL_RX, EX_FRAME_RX, EX_CTRL_TX, EX_FRAME_TX };
  struct ExEntry {
    uint32_t ts;
    uint8_t kind;
    uint8_t cmd_or_ctrl;      // ctrl byte, or cmd for frames
    uint16_t sender_or_addr;  // sender (frames) or polled address
    uint8_t len;
    bool marked;  // control byte only: the ninth bit read 1
    uint8_t data[EX_LOG_DATA];
  };
  ExEntry ex_[EX_LOG_N];
  uint8_t ex_count_{0};
  uint16_t ex_addr_{0};
  uint32_t ex_start_us_{0};
  bool ex_open_{false};
  uint32_t ex_last_ms_{0};
  void ex_start_(uint32_t ts, uint16_t addr);
  void ex_add_(uint32_t ts, uint8_t kind, uint8_t cmd_or_ctrl,
               uint16_t sender_or_addr, const uint8_t* data, uint8_t len,
               bool marked);
  void ex_flush_();

  // counters
  volatile uint32_t last_own_poll_ms_{0};
  volatile uint32_t polls_own_{0}, polls_other_{0};
  volatile uint32_t echo_filtered_{0}, anomalies_{0}, tx_sent_{0},
      tx_refused_{0};
  volatile uint32_t last_gap_us_{0};

  // Task-side foreign-node observation; entity publishing remains in the hub
  // adapter for now.
  BusObserver observer_;
  ScreenState screen_;  // what the panel shows: rows, symbol strip, knob

  // Content-request pump (protocol.md "The display slot"): refills while the
  // master is unready.

  // ---- task side state
  // -------------------------------------------------------
  uint32_t last_event_ts_{
      0};  // µs stamp of the handled event before this one (log tail)
  uint32_t next_summary_ms_{0};

#ifdef USE_TEXT_SENSOR
  struct RowSink {
    uint8_t row;
    text_sensor::TextSensor* sensor;
  };
  std::vector<RowSink> row_sinks_;
  text_sensor::TextSensor* key_name_sink_{nullptr};
  text_sensor::TextSensor* compressor_state_sink_{nullptr};
  std::vector<std::pair<uint8_t, text_sensor::TextSensor*>>
      f2025_word_hex_sinks_{};
  std::vector<std::pair<uint8_t, text_sensor::TextSensor*>>
      f2025_frame_hex_sinks_{};
#endif
#ifdef USE_NIBE_DISPLAY_WEB
  // ---- display adapter: snapshots and intents cross the seam; HTTP stays in
  // DisplayWeb ----
  DisplaySnapshot display_snapshot_();
  static DisplaySnapshot display_snapshot_trampoline_(void* context);
  static void web_action_trampoline_(void* context, const std::string& action);
  static void web_raw_trampoline_(void* context, const std::string& hex_text,
                                  bool add_checksum);
  void web_handle_action_(const std::string& action);
  void web_handle_raw_(const std::string& hex_text, bool add_checksum);
  DisplayWeb display_web_;
#endif
#ifdef USE_TIME
  time::RealTimeClock* time_source_{nullptr};
#endif
  // D4 clock answer config: opt-in and gated on a valid synced clock.
  bool d4_reply_{false};
  uint8_t d4_tail_{0x01};
#ifdef USE_SENSOR
  std::vector<std::pair<uint8_t, sensor::Sensor*>> counter_sinks_;
  std::vector<std::pair<F2025RegSpec, sensor::Sensor*>> f2025_reg_sinks_{};
  sensor::Sensor* gap_sink_{nullptr};
#endif
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor* polled_sink_{nullptr};
  struct SymbolSink {
    uint32_t mask;
    binary_sensor::BinarySensor* sensor;
  };
  std::vector<SymbolSink> symbol_sinks_;
#endif
};

/// Generated firmware instantiates exactly one of these types; both share the
/// NibeBus engine.
class PanelNibeBus final : public NibeBus {
 public:
  PanelNibeBus() : NibeBus(PANEL_PROFILE) {}
};

class RoomUnitNibeBus final : public NibeBus {
 public:
  RoomUnitNibeBus() : NibeBus(ROOM_UNIT_PROFILE) {}
};

}  // namespace esphome::nibe

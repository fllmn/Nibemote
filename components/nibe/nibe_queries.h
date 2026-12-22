#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esphome/core/hal.h"
#include "nibe_frame.h"

namespace esphome::nibe {

// Announce policy (hypotheses.md 1): 2 ENQ polls then 2 bare ACKs — emulator
// policy, not a wire fact.
static constexpr uint8_t ANNOUNCE_BURST = 2;
static constexpr uint8_t ANNOUNCE_BREATH = 2;

/// A frame's repeat rule, as the query that enqueues it declares it.
enum class Repeat : uint8_t { NO, YES };

/// State owned by the RE 10 report path, not by the panel's request/key relay
/// byte. Queries take a task-side snapshot at pump time; HA updates never touch
/// the ISR path.
struct Re10ReportState {
  uint8_t cmd{0x40};
  uint8_t id{0x05};
  uint8_t setpoint_byte{0x67};
  int16_t temp_tenths{180};
  uint32_t temp_version{0};

  /// A real setpoint change invalidates the period gate just like a
  /// temperature change; duplicate HA writes must not flood the bus.
  bool set_setpoint_byte(uint8_t value) {
    if (this->setpoint_byte == value) return false;
    this->setpoint_byte = value;
    this->temp_version++;
    return true;
  }
};

/// What a query may know about the engine: send a frame, read the state it
/// decides on. One context, not three — NibeBus is the only implementer and
/// passes itself once (ADR-0003).
class QueryContext {
 public:
  virtual ~QueryContext() = default;
  virtual bool send(uint8_t cmd, const uint8_t* data, size_t len,
                    Repeat repeat) = 0;
  /// the master delivered the first content row, so the request phase is over
  virtual bool content_complete() = 0;
  virtual bool queue_empty() = 0;
  virtual bool
  queue_has_once() = 0;  // a once-off frame (key, menu reply, clock) is waiting
  virtual uint32_t queue_used() = 0;
  /// cmd-0x40 data[1]: panel relay byte, or the RE 10 shared setpoint byte
  virtual uint8_t request_byte() const = 0;
  /// RE 10 report-owned state, read as one snapshot at pump time (hypotheses.md
  /// 7).
  virtual Re10ReportState re10_report() const = 0;
};

/// One outbound command: the frame it builds, when it repeats, what it means.
/// Task context only; adding a command means adding one unit and one
/// registration line.
class Query {
 public:
  virtual ~Query() = default;
  virtual const char* name() const = 0;
  /// Offer one frame; false when this query has nothing to say right now.
  virtual bool pump(QueryContext& context) { return false; }
};

/// Content request `40 <relay/setpoint> 00 00`, repeated until the master
/// delivers the first content row.
class ContentRequestQuery : public Query {
 public:
  const char* name() const override { return "content-request"; }
  void arm() { this->active_ = true; }
  void disarm() { this->active_ = false; }
  bool active() const { return this->active_; }
  bool pump(QueryContext& context) override;

 private:
  bool active_{false};
};

/// Key and knob events: cmd 0x40, one shot per press. The unit stays
/// registered so the outbound command surface (dump_config) lists it; the
/// frame grammar itself is planned by NodeEmulator::plan_key_frame, because
/// the room-unit knob layout depends on the report state the emulator owns
/// (ADR-0003/0005).
class KeyQuery : public Query {
 public:
  const char* name() const override { return "key"; }
};

/// Register read: cmd 0x72, data `05 <reg>` — one shot.
class RegisterQuery : public Query {
 public:
  const char* name() const override { return "register-read"; }
  bool read(QueryContext& context, uint8_t register_number);
};

/// Menu/state query 0x32, empty payload — one shot. An experiment: on the wire
/// it has only been seen master->panel, so the master's answer/ETX/silence is
/// the result (commands.md).
class MenuStateQuery : public Query {
 public:
  const char* name() const override { return "menu-state-0x32"; }
  bool ask(QueryContext& context);
};

/// RE 10 temperature-report volunteer (hypotheses.md 7): repeats the report
/// frame `cmd <report.cmd> data [report.id, report.setpoint_byte, count_hi,
/// count_lo]` on granted polls, period-gated. The count comes from the
/// empirical LOWER-BRANCH inverse in nibe_codec; invalid or out-of-range
/// temperatures produce no frame. No key press is involved — keys navigate the
/// master's menu (phase 2e), so this delivery path leaves the room screen
/// current and its ~7 s repaints rendering each report. Fields are read live
/// from the context at pump time; a changed temperature version bypasses the
/// repeat period at the next scheduling opportunity.
class ProbeReportQuery : public Query {
 public:
  const char* name() const override { return "probe-report"; }
  void set_enabled(bool on) { this->enabled_ = on; }
  void set_period_ms(uint32_t ms) { this->period_ms_ = ms; }
  bool enabled() const { return this->enabled_; }
  uint32_t period_ms() const { return this->period_ms_; }
  bool pump(QueryContext& context) override;

 private:
  bool enabled_{false};
  uint32_t period_ms_{5000};
  uint32_t last_sent_ms_{0};  // 0 = never sent (millis() is ~0 only at boot)
  uint32_t last_reported_temp_version_{
      0};  // last version that was actually queued
};

/// Repeat scheduling and the poll-reply policy: ENQ iff something is
/// deliverable, else a burst/breath governor so the master gets bare slots to
/// push content into.
class QueryScheduler {
 public:
  void add(Query* query) {
    if (this->query_count_ < MAX_QUERIES) {
      this->queries_[this->query_count_++] = query;
    }
  }
  /// Registration declares the outbound command surface (dump_config lists it).
  /// One-shot units are triggered directly by the entity that wants them; only
  /// repeatables pump here. How many entries refill tops the queue up to (the
  /// engine sets half its capacity).
  void set_fill_target(uint32_t target) { this->queue_fill_target_ = target; }
  /// Top up repeatable frames (loop rate).
  void refill(QueryContext& context);
  /// The reply byte for a poll to our slot, from the queue as the loop left it.
  uint8_t poll_reply(QueryContext& context);
  void reset_governor() {
    this->enq_streak_ = 0;
    this->bare_ack_polls_remaining_ = 0;
  }
  /// The registered command surface, for dump_config.
  size_t count() const { return this->query_count_; }
  Query* at(size_t index) const {
    return index < this->query_count_ ? this->queries_[index] : nullptr;
  }

 private:
  static constexpr size_t MAX_QUERIES = 8;
  Query* queries_[MAX_QUERIES]{};
  size_t query_count_{0};
  uint32_t queue_fill_target_{1};
  uint8_t enq_streak_{0};  // consecutive ENQ-answered own polls
  uint8_t bare_ack_polls_remaining_{
      0};  // bare-ACK polls remaining in the current breath
};

}  // namespace esphome::nibe

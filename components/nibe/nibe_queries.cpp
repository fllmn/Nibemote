#include "nibe_queries.h"
#include "nibe_codec.h"

namespace esphome::nibe {

bool ContentRequestQuery::pump(QueryContext& context) {
  if (!this->active_ || context.content_complete()) {
    return false;
  }
  uint8_t data[4] = {0x40, context.request_byte(), 0x00,
                     0x00};  // data[0] = content-request id (commands.md)
  return context.send(CMD_ANNOUNCE, data, sizeof(data), Repeat::YES);
}

bool KeyQuery::press(QueryContext& context, uint8_t key, uint8_t value) {
  uint8_t data[4] = {
      key, value, 0,
      0};  // data[1]: relaid system value / knob placement (commands.md)
  return context.send(CMD_KEY, data, sizeof(data), Repeat::NO);
}

bool RegisterQuery::read(QueryContext& context, uint8_t register_number) {
  uint8_t data[2] = {REG_PREFIX, register_number};
  return context.send(CMD_REG_READ, data, sizeof(data), Repeat::NO);
}

bool MenuStateQuery::ask(QueryContext& context) {
  uint8_t data[1] = {
      0x00};  // the master's own 0x32 carries one 00 byte (captures)
  return context.send(CMD_STATE_QUERY, data, sizeof(data), Repeat::NO);
}

bool ProbeReportQuery::pump(QueryContext& context) {
  if (!this->enabled_) {
    return false;
  }
  const uint32_t current_time_ms = millis();
  const Re10ReportState report = context.re10_report();
  if (this->last_sent_ms_ != 0 &&
      report.temp_version == this->last_reported_temp_version_ &&
      current_time_ms - this->last_sent_ms_ < this->period_ms_) {
    return false;
  }
  uint8_t data[4];
  if (!re10_encode_report(report.temp_tenths, report.id, report.setpoint_byte,
                          data)) {
    return false;  // outside the empirical lower range: never clamp into a
                   // misleading count
  }
  if (!context.send(report.cmd, data, sizeof(data), Repeat::NO)) {
    return false;
  }
  this->last_sent_ms_ = current_time_ms;
  this->last_reported_temp_version_ = report.temp_version;
  return true;
}

void QueryScheduler::refill(QueryContext& context) {
  if (context.queue_has_once()) {
    return;  // a real answer goes first — requests pause while it is queued
  }
  for (;;) {
    if (context.queue_used() >= this->queue_fill_target_) {
      return;  // fill to half: slots stay free for keys and replies
    }
    bool queued = false;
    for (size_t query_index = 0; query_index < this->query_count_;
         query_index++) {
      if (this->queries_[query_index]->pump(context)) {
        queued = true;
      }
    }
    if (!queued) {
      return;
    }
  }
}

uint8_t QueryScheduler::poll_reply(QueryContext& context) {
  // classify from the queue as the loop left it: refill runs after the poll
  // (loop / tx notice), exactly as the shipped governor did — refilling here
  // would hide the empty-queue reset
  if (context.queue_empty()) {
    this->enq_streak_ = 0;
    this->bare_ack_polls_remaining_ = 0;
    return CTRL_ACK;  // nothing deliverable
  }
  if (context.queue_has_once()) {
    this->enq_streak_ = 0;
    this->bare_ack_polls_remaining_ = 0;
    return CTRL_ENQ;  // real answers are never throttled (don't starve)
  }
  if (this->bare_ack_polls_remaining_ > 0) {
    this->bare_ack_polls_remaining_--;
    return CTRL_ACK;  // breath poll: requests stay queued, the master pushes
                      // into the free slot
  }
  if (this->enq_streak_ >= ANNOUNCE_BURST) {
    this->enq_streak_ = 0;
    this->bare_ack_polls_remaining_ = ANNOUNCE_BREATH - 1;
    return CTRL_ACK;  // burst spent: open bare slots for the master
  }
  this->enq_streak_++;
  return CTRL_ENQ;
}

}  // namespace esphome::nibe

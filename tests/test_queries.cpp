// Task-side query tests for the RE 10 room-unit temperature report.
#include <array>
#include <cstdio>
#include <cstring>

#include "nibe_queries.h"

using namespace esphome::nibe;

static uint32_t fake_time_ms = 0;
namespace esphome {
uint32_t millis() { return fake_time_ms; }
}  // namespace esphome

namespace {

int failures = 0;
#define CHECK(condition)                                               \
  do {                                                                 \
    if (!(condition)) {                                                \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
      failures++;                                                      \
    }                                                                  \
  } while (0)

class FakeContext : public QueryContext {
 public:
  bool send(uint8_t cmd, const uint8_t* data, size_t len,
            Repeat repeat) override {
    (void)repeat;
    if (len > this->payload.size()) return false;
    this->sent_command = cmd;
    this->sent_length = len;
    std::memcpy(this->payload.data(), data, len);
    this->send_count++;
    return this->send_result;
  }
  bool content_complete() override { return true; }
  bool queue_empty() override { return false; }
  bool queue_has_once() override { return false; }
  uint32_t queue_used() override { return 0; }
  uint8_t request_byte() const override {
    return 0x88;
  }  // deliberately different from report setpoint
  Re10ReportState re10_report() const override { return this->report_state; }

  Re10ReportState report_state{};
  bool send_result{true};
  uint8_t sent_command{0};
  size_t sent_length{0};
  std::array<uint8_t, 4> payload{};
  int send_count{0};
};

void check_payload(const FakeContext& context, uint8_t count_high,
                   uint8_t count_low, uint8_t setpoint_byte = 0x67) {
  CHECK(context.sent_command == 0x40);
  CHECK(context.sent_length == 4);
  CHECK(context.payload[0] == 0x05);
  CHECK(context.payload[1] == setpoint_byte);
  CHECK(context.payload[2] == count_high);
  CHECK(context.payload[3] == count_low);
}

void test_payload_and_period() {
  FakeContext context;
  ProbeReportQuery query;
  query.set_enabled(true);
  query.set_period_ms(5000);

  fake_time_ms = 1000;
  CHECK(query.pump(context));
  CHECK(context.send_count == 1);
  check_payload(context, 0x01, 0xDE);  // wire-confirmed 18.0 C -> 0x01DE

  fake_time_ms = 2000;
  CHECK(!query.pump(context));
  CHECK(context.send_count == 1);

  fake_time_ms = 6000;
  CHECK(query.pump(context));
  CHECK(context.send_count == 2);
}

void test_temperature_change_sends_immediately() {
  FakeContext context;
  ProbeReportQuery query;
  query.set_enabled(true);
  query.set_period_ms(5000);

  fake_time_ms = 1000;
  CHECK(query.pump(context));
  CHECK(context.send_count == 1);

  fake_time_ms = 2000;  // inside the five-second period
  context.report_state.temp_tenths = 215;
  context.report_state.temp_version = 1;
  CHECK(query.pump(context));
  CHECK(context.send_count == 2);
  check_payload(context, 0x01, 0xB6);  // dense-capture 21.5 C -> 0x01B6
}

void test_setpoint_change_sends_immediately_once() {
  FakeContext context;
  ProbeReportQuery query;
  query.set_enabled(true);
  query.set_period_ms(5000);

  fake_time_ms = 1000;
  CHECK(query.pump(context));
  CHECK(context.send_count == 1);

  fake_time_ms = 2000;  // inside the five-second period
  CHECK(context.report_state.set_setpoint_byte(0x5A));
  CHECK(context.report_state.temp_version == 1);
  CHECK(!context.report_state.set_setpoint_byte(0x5A));
  CHECK(context.report_state.temp_version == 1);
  CHECK(query.pump(context));
  CHECK(context.send_count == 2);
  check_payload(context, 0x01, 0xDE, 0x5A);

  fake_time_ms = 3000;
  CHECK(!query.pump(context));
  CHECK(context.send_count == 2);
}

void test_invalid_temperature_sends_nothing() {
  FakeContext context;
  context.report_state.temp_tenths = -791;
  ProbeReportQuery query;
  query.set_enabled(true);
  fake_time_ms = 1000;
  CHECK(!query.pump(context));
  CHECK(context.send_count == 0);
}

}  // namespace

int main() {
  test_payload_and_period();
  test_temperature_change_sends_immediately();
  test_setpoint_change_sends_immediately_once();
  test_invalid_temperature_sends_nothing();
  if (failures == 0)
    std::printf("query tests: all checks passed\n");
  else
    std::printf("query tests: %d check(s) FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}

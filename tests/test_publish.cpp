// Plain-C++ tests for the entity-sink adapter: publish routing and ordering
// with fake sinks (the stubs under tests/stubs record every publish_state).
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "nibe_publish.h"

using namespace esphome::nibe;
using esphome::binary_sensor::BinarySensor;
using esphome::sensor::Sensor;
using esphome::text_sensor::TextSensor;

namespace {

int failures = 0;
#define CHECK(condition)                                               \
  do {                                                                 \
    if (!(condition)) {                                                \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
      failures++;                                                      \
    }                                                                  \
  } while (0)

void test_row_routing() {
  EntityPublisher publisher;
  TextSensor row1, row2, row3, row4;
  publisher.attach_row_sensor(1, &row1);
  publisher.attach_row_sensor(2, &row2);
  publisher.attach_row_sensor(3, &row3);
  publisher.attach_row_sensor(4, &row4);

  ScreenState screen;
  screen.set_row(2, "Hello");
  publisher.publish_screen_row(2, screen, "AA BB");
  CHECK(row2.states.size() == 1 && row2.states[0] == "Hello");
  CHECK(row1.states.empty() && row3.states.empty() && row4.states.empty());

  // row 1 is the symbol strip: row-1 sinks get the raw hex, not row text
  publisher.publish_screen_row(1, screen, "AA BB");
  CHECK(row1.states.size() == 1 && row1.states[0] == "AA BB");
  CHECK(row2.states.size() == 1);
}

void test_symbol_strip_publishing_and_order() {
  EntityPublisher publisher;
  BinarySensor compressor, pump;
  TextSensor state_text, row1;
  publisher.attach_symbol(&compressor, symbol_mask(SYM_COMPRESSOR_RUNNING));
  publisher.attach_symbol(&pump, symbol_mask(SYM_PUMP));
  publisher.attach_compressor_state(&state_text);
  publisher.attach_row_sensor(1, &row1);

  ScreenState screen;
  const uint8_t strip[3] = {0x80, 0x00, 0x00};  // b0.7: compressor running
  screen.set_symbols(strip, sizeof(strip));

  esphome::publish_log().clear();
  publisher.publish_screen_row(1, screen, "80 00 00");

  CHECK(compressor.states.size() == 1 && compressor.states[0]);
  CHECK(pump.states.size() == 1 && !pump.states[0]);
  CHECK(state_text.states.size() == 1 && state_text.states[0] == "running");
  CHECK(row1.states.size() == 1 && row1.states[0] == "80 00 00");

  // ordering: symbol sinks, then the compact state text, then the row-1 hex
  const std::vector<std::string>& log = esphome::publish_log();
  CHECK(log.size() == 4);
  CHECK(log[0] == "binary:1");
  CHECK(log[1] == "binary:0");
  CHECK(log[2] == "text:running");
  CHECK(log[3] == "text:80 00 00");
}

void test_observation_routing_and_order() {
  EntityPublisher publisher;
  TextSensor word0_hex, frame_hex;
  Sensor reg;
  publisher.attach_f20xx_word_hex(0, &word0_hex);
  publisher.attach_f20xx_frame_hex(CMD_SENSOR, &frame_hex);
  publisher.attach_f20xx_register(CMD_STATUS, 0, 1.0f, false, &reg);

  BusObserver observer;

  // sensor block: word 0 is 0xFFBA little-endian (-70 tenths)
  const uint8_t block[19] = {0xBA, 0xFF, 0x0A, 0x00, 0x64, 0x00, 0x11,
                             0x00, 0x74, 0x01, 0x00, 0x40, 0x00, 0x00,
                             0x01, 0x80, 0xA0, 0x01, 0x20};
  const FrameView sensor_frame{CMD_SENSOR, ADDR_HEAT_PUMP, block, sizeof(block)};
  const BusObservation sensor_obs = observer.observe(sensor_frame);
  CHECK(sensor_obs.f20xx_sensor);

  esphome::publish_log().clear();
  publisher.publish_observation(sensor_frame, sensor_obs, "BA FF 0A");
  CHECK(word0_hex.states.size() == 1 && word0_hex.states[0] == "0xFFBA");
  CHECK(frame_hex.states.size() == 1 && frame_hex.states[0] == "BA FF 0A");
  CHECK(reg.states.empty());  // no register sink for CMD_SENSOR

  // status answer: the generic register decodes, the sensor-word sink stays
  // quiet, the frame-hex sink only fires for its own cmd
  const uint8_t status_data[2] = {0x01, 0x00};
  const FrameView status_frame{CMD_STATUS, ADDR_HEAT_PUMP, status_data,
                               sizeof(status_data)};
  const BusObservation status_obs = observer.observe(status_frame);
  CHECK(status_obs.f20xx_frame && !status_obs.f20xx_sensor);

  esphome::publish_log().clear();
  publisher.publish_observation(status_frame, status_obs, "01 00");
  CHECK(word0_hex.states.size() == 1);  // unchanged
  CHECK(reg.states.size() == 1 && reg.states[0] == 1.0f);
  CHECK(frame_hex.states.size() == 1);  // CMD_SENSOR sink, not CMD_STATUS

  // the status frame fires only the register path: no sensor words, no
  // CMD_SENSOR frame hex
  const std::vector<std::string>& log = esphome::publish_log();
  CHECK(log.size() == 1);
  CHECK(log[0] == "sensor:1");
}

void test_observation_order_words_before_hex() {
  EntityPublisher publisher;
  TextSensor word0_hex, frame_hex;
  publisher.attach_f20xx_word_hex(0, &word0_hex);
  publisher.attach_f20xx_frame_hex(CMD_SENSOR, &frame_hex);

  BusObserver observer;
  const uint8_t block[19] = {0xBA, 0xFF, 0x0A, 0x00, 0x64, 0x00, 0x11,
                             0x00, 0x74, 0x01, 0x00, 0x40, 0x00, 0x00,
                             0x01, 0x80, 0xA0, 0x01, 0x20};
  const FrameView frame{CMD_SENSOR, ADDR_HEAT_PUMP, block, sizeof(block)};
  const BusObservation observation = observer.observe(frame);

  esphome::publish_log().clear();
  publisher.publish_observation(frame, observation, "BA FF");
  const std::vector<std::string>& log = esphome::publish_log();
  CHECK(log.size() == 2);
  CHECK(log[0] == "text:0xFFBA");  // words before the frame hex
  CHECK(log[1] == "text:BA FF");
}

void test_key_names() {
  EntityPublisher publisher;
  TextSensor key_sink;
  publisher.attach_key_name(&key_sink);

  CHECK(std::strcmp(publisher.key_name(0), "?") == 0);
  CHECK(std::strcmp(publisher.key_name(1), "PLUS") == 0);
  CHECK(std::strcmp(publisher.key_name(2), "MINUS") == 0);
  CHECK(std::strcmp(publisher.key_name(3), "?") == 0);
  CHECK(std::strcmp(publisher.key_name(4), "ENTER") == 0);
  CHECK(std::strcmp(publisher.key_name(9), "?") == 0);  // out of range

  publisher.publish_key_name(1);
  CHECK(key_sink.states.size() == 1 && key_sink.states[0] == "PLUS");
}

void test_summary_mapping() {
  EntityPublisher publisher;
  Sensor counters[10];
  Sensor gap;
  for (uint8_t i = 0; i < 10; i++) publisher.attach_counter(i, &counters[i]);
  publisher.attach_gap_sensor(&gap);

  SummarySnapshot summary;
  summary.frames_ok = 100;
  summary.frames_bad = 2;
  summary.polls_own = 30;
  summary.polls_other = 40;
  summary.tx_sent = 50;
  summary.anomalies = 6;
  summary.echo_filtered = 7;
  summary.wire_overflow = 8;
  summary.parity_errors = 9;
  summary.framing_errors = 10;
  summary.gap_seconds = 1.5f;
  publisher.publish_summary(summary);

  const float expected[10] = {100, 2, 30, 40, 50, 6, 7, 8, 9, 10};
  for (uint8_t i = 0; i < 10; i++) {
    CHECK(counters[i].states.size() == 1);
    CHECK(counters[i].states[0] == expected[i]);
  }
  CHECK(gap.states.size() == 1 && gap.states[0] == 1.5f);
}

void test_polled() {
  EntityPublisher publisher;
  BinarySensor polled;
  publisher.attach_polled(&polled);
  publisher.publish_polled(true);
  publisher.publish_polled(false);
  CHECK(polled.states.size() == 2);
  CHECK(polled.states[0] && !polled.states[1]);
}

void test_no_sinks_is_a_no_op() {
  esphome::publish_log().clear();
  EntityPublisher publisher;
  ScreenState screen;
  const uint8_t strip[3] = {0x80, 0x00, 0x00};
  screen.set_symbols(strip, sizeof(strip));
  const uint8_t block[2] = {0x01, 0x00};
  const FrameView frame{CMD_STATUS, ADDR_HEAT_PUMP, block, sizeof(block)};
  BusObserver observer;
  const BusObservation observation = observer.observe(frame);
  SummarySnapshot summary;

  // nothing attached: every entry point must be a safe no-op
  publisher.publish_screen_row(1, screen, "80 00 00");
  publisher.publish_screen_row(2, screen, "");
  publisher.publish_observation(frame, observation, "01 00");
  publisher.publish_key_name(1);
  publisher.publish_summary(summary);
  publisher.publish_polled(true);
  CHECK(esphome::publish_log().empty());
}

}  // namespace

int main() {
  test_row_routing();
  test_symbol_strip_publishing_and_order();
  test_observation_routing_and_order();
  test_observation_order_words_before_hex();
  test_key_names();
  test_summary_mapping();
  test_polled();
  test_no_sinks_is_a_no_op();
  if (failures == 0)
    std::printf("publish tests: all checks passed\n");
  else
    std::printf("publish tests: %d check(s) FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}

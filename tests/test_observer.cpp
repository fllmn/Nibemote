// Plain-C++ characterization tests for the task-side foreign-node observer.
#include <cstdio>

#include "nibe_observer.h"

using namespace esphome::nibe;

static int failures = 0;
#define CHECK(condition)                                               \
  do {                                                                 \
    if (!(condition)) {                                                \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
      failures++;                                                      \
    }                                                                  \
  } while (0)

static void test_f20xx_snapshot() {
  const uint8_t block[19] = {0xBA, 0xFF, 0x0A, 0x00, 0x64, 0x00, 0x11,
                             0x00, 0x74, 0x01, 0x00, 0x40, 0x00, 0x00,
                             0x01, 0x80, 0xA0, 0x01, 0x20};
  const FrameView frame{CMD_SENSOR, ADDR_HEAT_PUMP, block, sizeof(block)};
  BusObserver observer;
  const BusObservation observation = observer.observe(frame);

  CHECK(observation.f20xx_frame);
  CHECK(observation.f20xx_sensor);
  int16_t raw_value = 0;
  CHECK(observation.f20xx_word(0, &raw_value) && raw_value == -70);
  CHECK(observation.f20xx_word(1, &raw_value) && raw_value == 10);
  CHECK(observation.f20xx_word(4, &raw_value) && raw_value == 372);
  CHECK(observation.f20xx_word(8, &raw_value) && raw_value == 0x01A0);
  CHECK(!observation.f20xx_word(9, &raw_value));
  CHECK(!observation.f20xx_word(0, nullptr));

  const uint8_t status_data[2] = {0x01, 0x00};
  const FrameView status{CMD_STATUS, ADDR_HEAT_PUMP, status_data,
                         sizeof(status_data)};
  const BusObservation status_observation = observer.observe(status);
  CHECK(status_observation.f20xx_frame);
  CHECK(!status_observation.f20xx_sensor);
  CHECK(!status_observation.f20xx_word(0, &raw_value));

  const FrameView panel{CMD_STATUS, ADDR_PANEL, status_data,
                        sizeof(status_data)};
  const BusObservation panel_observation = observer.observe(panel);
  CHECK(!panel_observation.f20xx_frame);
  CHECK(!panel_observation.f20xx_sensor);
}

static void test_register_pairing_snapshot() {
  const uint8_t request_data[2] = {REG_PREFIX, 0x11};
  const FrameView request{CMD_REG_READ, ADDR_VVM300, request_data,
                          sizeof(request_data)};
  const uint8_t answer_data[1] = {0x14};
  const FrameView answer{CMD_REG_READ, ADDR_HEAT_PUMP, answer_data,
                         sizeof(answer_data)};

  BusObserver observer;
  BusObservation observation;
  observer.observe_register(request, ADDR_HEAT_PUMP, observation);
  CHECK(!observation.register_answer);
  observer.on_poll(ADDR_HEAT_PUMP);
  observer.observe_register(answer, ADDR_HEAT_PUMP, observation);
  CHECK(observation.register_answer);
  CHECK(observation.register_number == 0x11);

  // One answer consumes the pairing.
  observer.observe_register(answer, ADDR_HEAT_PUMP, observation);
  CHECK(!observation.register_answer);
}

static void test_register_pairing_closed_by_poll_or_bad_request() {
  const uint8_t request_data[2] = {REG_PREFIX, 0x22};
  const FrameView request{CMD_REG_READ, ADDR_VVM300, request_data,
                          sizeof(request_data)};
  const uint8_t answer_data[1] = {0x00};
  const FrameView answer{CMD_REG_READ, ADDR_HEAT_PUMP, answer_data,
                         sizeof(answer_data)};

  {
    BusObserver observer;
    BusObservation observation;
    observer.observe_register(request, ADDR_HEAT_PUMP, observation);
    observer.on_poll(ADDR_PANEL);
    observer.observe_register(answer, ADDR_HEAT_PUMP, observation);
    CHECK(!observation.register_answer);
  }

  {
    BusObserver observer;
    BusObservation observation;
    observer.observe_register(request, ADDR_HEAT_PUMP, observation);
    const uint8_t bad_data[2] = {0x04, 0x22};
    const FrameView bad_request{CMD_REG_READ, ADDR_VVM300, bad_data,
                                sizeof(bad_data)};
    observer.observe_register(bad_request, ADDR_HEAT_PUMP, observation);
    observer.observe_register(answer, ADDR_HEAT_PUMP, observation);
    CHECK(!observation.register_answer);
  }
}

int main() {
  test_f20xx_snapshot();
  test_register_pairing_snapshot();
  test_register_pairing_closed_by_poll_or_bad_request();
  if (failures == 0)
    std::printf("observer tests: all checks passed\n");
  else
    std::printf("observer tests: %d check(s) FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}

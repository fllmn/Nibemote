#include "nibe_observer.h"

namespace esphome::nibe {

bool BusObservation::f20xx_word(uint8_t index, int16_t* raw) const {
  if (raw == nullptr || index >= this->f20xx_words.size() ||
      !this->f20xx_word_valid[index]) {
    return false;
  }
  *raw = this->f20xx_words[index];
  return true;
}

void BusObserver::on_poll(uint16_t polled_address) {
  this->register_pairing_.poll(polled_address);
}

BusObservation BusObserver::observe(const FrameView& frame) const {
  BusObservation observation;
  observation.f20xx_frame = frame.sender == ADDR_HEAT_PUMP;
  if (!observation.f20xx_frame) {
    return observation;
  }

  observation.f20xx_sensor = frame.cmd == CMD_SENSOR;
  if (observation.f20xx_sensor) {
    for (size_t word_index = 0; word_index < observation.f20xx_words.size();
         word_index++) {
      observation.f20xx_word_valid[word_index] =
          f20xx_word(frame, static_cast<uint8_t>(word_index),
                     &observation.f20xx_words[word_index]);
    }
  }
  return observation;
}

void BusObserver::observe_register(const FrameView& frame,
                                   uint16_t polled_address,
                                   BusObservation& observation) {
  observation.register_answer = false;
  observation.register_number = 0;
  if (frame.cmd != CMD_REG_READ) {
    return;
  }

  uint8_t register_number = 0;
  if (frame.sender == ADDR_VVM300) {
    if (parse_register_request(frame, &register_number)) {
      this->register_pairing_.request(register_number, polled_address);
    } else {
      this->register_pairing_.clear();
    }
  } else if (this->register_pairing_.answer(frame, &register_number)) {
    observation.register_answer = true;
    observation.register_number = register_number;
    this->register_pairing_.clear();
  }
}

}  // namespace esphome::nibe

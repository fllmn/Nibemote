#include "nibe_screen.h"

#include "nibe_codec.h"

namespace esphome::nibe {

void ScreenState::set_row(uint8_t row_index, const char* utf8) {
  if (!valid_row_(row_index)) {
    return;
  }
  char* destination_row = this->row_text_[row_index - 2];
  size_t char_index = 0;
  for (; utf8[char_index] != 0 && char_index + 1 < ROW_CAP; char_index++) {
    destination_row[char_index] = utf8[char_index];
  }
  destination_row[char_index] = 0;
  this->seen_row_mask_ |= static_cast<uint8_t>(1u << (row_index - 2));
}

void ScreenState::set_symbols(const uint8_t* raw_bytes, uint8_t symbol_count) {
  this->symbol_count_ = raw_bytes == nullptr
                            ? 0
                            : (symbol_count < SYM_CAP ? symbol_count : SYM_CAP);
  for (uint8_t symbol_index = 0; symbol_index < this->symbol_count_;
       symbol_index++) {
    this->symbol_bytes_[symbol_index] = raw_bytes[symbol_index];
  }
  this->symbol_flags_ = decode_symbol_bits(raw_bytes, this->symbol_count_);
}

const char* ScreenState::row(uint8_t row_index) const {
  if (!valid_row_(row_index)) {
    return "";
  }
  return this->row_text_[row_index - 2];
}

}  // namespace esphome::nibe

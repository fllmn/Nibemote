// Plain-C++ tests for the pure decode/encode helpers (no ESPHome, no
// transport). Run with `make test`; the gate runs it after compiling the
// firmware.
#include <cstdio>
#include <cstring>

#include "nibe_codec.h"

using namespace esphome::nibe;

static int failures = 0;

#define CHECK(cond)                                               \
  do {                                                            \
    if (!(cond)) {                                                \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      failures++;                                                 \
    }                                                             \
  } while (0)

int main() {
  // --- frame codec: build_frame lays out cmd, sender, len, data, XOR-8 ---
  {
    const uint8_t data[2] = {0x05, 0x11};
    uint8_t frame_buffer[16];
    size_t frame_length =
        build_frame(frame_buffer, sizeof(frame_buffer), CMD_REG_READ,
                    ADDR_PANEL, data, sizeof(data));
    CHECK(frame_length == 7);
    CHECK(frame_buffer[0] == 0x72);
    CHECK(frame_buffer[1] == 0x00 && frame_buffer[2] == 0xF9);
    CHECK(frame_buffer[3] == 0x02);
    CHECK(frame_buffer[4] == 0x05 && frame_buffer[5] == 0x11);
    CHECK(frame_buffer[6] == checksum8(frame_buffer, 6));
    CHECK(build_frame(frame_buffer, 4, CMD_KEY, 0, data, sizeof(data)) ==
          0);  // too small
  }

  // --- display rows: Latin-1 bytes become UTF-8 and the first NUL ends the row
  // ---
  {
    const uint8_t row[] = {'A', 0xB0, 'C', 0x00, 'X'};
    const std::string text = latin1_to_utf8(row, sizeof(row));
    CHECK(text.size() == 4);
    CHECK((uint8_t)text[0] == 0x41);
    CHECK((uint8_t)text[1] == 0xC2 && (uint8_t)text[2] == 0xB0);  // degree sign
    CHECK((uint8_t)text[3] == 0x43);
    CHECK(latin1_to_utf8(nullptr, 0).empty());

    const uint8_t highest[] = {0xFF};
    const std::string utf8 = latin1_to_utf8(highest, sizeof(highest));
    CHECK(utf8.size() == 2);
    CHECK((uint8_t)utf8[0] == 0xC3 && (uint8_t)utf8[1] == 0xBF);
  }

  // --- F20xx sensor block: 19 bytes, signed LE words ---
  {
    const uint8_t block[19] = {0xBA, 0xFF, 0x0A, 0x00, 0x64, 0x00, 0x11,
                               0x00, 0x74, 0x01, 0x00, 0x40, 0x00, 0x00,
                               0x01, 0x80, 0xA0, 0x01, 0x20};
    FrameView frame{CMD_SENSOR, ADDR_HEAT_PUMP, block, sizeof(block)};
    int16_t word = 0;
    CHECK(f20xx_word(frame, 0, &word) && word == -70);  // 0xFFBA
    CHECK(f20xx_word(frame, 1, &word) && word == 10);
    CHECK(f20xx_word(frame, 2, &word) && word == 100);
    CHECK(f20xx_word(frame, 4, &word) && word == 372);  // 0x0174
    CHECK(f20xx_word(frame, 8, &word));   // last complete word: bytes 16..17
    CHECK(!f20xx_word(frame, 9, &word));  // past the 18 payload bytes
    CHECK(celsius_from_tenths(-70) == -7.0f);
    CHECK(celsius_from_tenths(372) == 37.2f);
  }

  // --- row-1 symbol strip: compressor running + fan speed A/B + hot
  // water/pump/heating/defrost ---
  {
    const uint8_t strip[3] = {
        0xA0, 0xC0, 0x89};  // running + fan B, extra/hw A, pump+heat+defrost
    uint32_t flags = decode_symbol_bits(strip, sizeof(strip));
    CHECK(flags & symbol_mask(SYM_COMPRESSOR_RUNNING));
    CHECK(flags & symbol_mask(SYM_FAN_B));
    CHECK(!(flags & symbol_mask(SYM_FAN_A)));
    CHECK(flags & symbol_mask(SYM_HOT_WATER));
    CHECK(flags & symbol_mask(SYM_HOT_WATER_A));
    CHECK(flags & symbol_mask(SYM_PUMP));
    CHECK(flags & symbol_mask(SYM_HEATING));
    CHECK(flags & symbol_mask(SYM_DEFROST));
    CHECK(!(flags & symbol_mask(SYM_HOT_WATER_B)));

    const uint8_t fan_a[1] = {0x40};
    CHECK(decode_symbol_bits(fan_a, sizeof(fan_a)) == symbol_mask(SYM_FAN_A));
    const uint8_t running_a[1] = {0xC0};
    CHECK(decode_symbol_bits(running_a, sizeof(running_a)) ==
          (symbol_mask(SYM_COMPRESSOR_RUNNING) | symbol_mask(SYM_FAN_A)));

    const uint8_t unknown[3] = {0x10, 0x00, 0x00};  // b0.4 is unmapped: no flag
    CHECK(decode_symbol_bits(unknown, sizeof(unknown)) == 0);
    const uint8_t short_strip[1] = {0x20};
    CHECK(decode_symbol_bits(short_strip, sizeof(short_strip)) &
          symbol_mask(SYM_FAN_B));
    CHECK(!(decode_symbol_bits(short_strip, sizeof(short_strip)) &
            symbol_mask(SYM_PUMP)));
    CHECK(decode_symbol_bits(nullptr, sizeof(strip)) == 0);

    char state_buffer[32];
    describe_symbol_state(0, state_buffer, sizeof(state_buffer));
    CHECK(std::strcmp(state_buffer, "off") == 0);
    describe_symbol_state(
        symbol_mask(SYM_COMPRESSOR_RUNNING) | symbol_mask(SYM_FAN_A),
        state_buffer, sizeof(state_buffer));
    CHECK(std::strcmp(state_buffer, "running / fan A") == 0);
    describe_symbol_state(symbol_mask(SYM_FAN_B), state_buffer,
                          sizeof(state_buffer));
    CHECK(std::strcmp(state_buffer, "off / fan B") == 0);
    describe_symbol_state(symbol_mask(SYM_COMPRESSOR_RUNNING) |
                              symbol_mask(SYM_FAN_A) | symbol_mask(SYM_FAN_B),
                          state_buffer, sizeof(state_buffer));
    CHECK(std::strcmp(state_buffer, "running / fan A+B") == 0);

    for (size_t i = 0; i < SYMBOL_BIT_COUNT; i++) {
      CHECK(SYMBOL_BITS[i].byte < 3);
      CHECK(SYMBOL_BITS[i].bit < 8);
    }
  }

  // --- generic F20xx register: signed/unsigned, scale, bounds ---
  {
    const uint8_t block[4] = {0x9C, 0xFF, 0x2C, 0x01};
    FrameView frame{CMD_STATUS, ADDR_HEAT_PUMP, block, sizeof(block)};
    float value = 0;
    CHECK(f20xx_register(frame, 0, true, 1.0f, &value) && value == -100.0f);
    CHECK(f20xx_register(frame, 0, false, 1.0f, &value) && value == 65436.0f);
    CHECK(f20xx_register(frame, 2, true, 0.5f, &value) &&
          value == 150.0f);                                // 300 * 0.5
    CHECK(!f20xx_register(frame, 3, true, 1.0f, &value));  // needs two bytes
  }

  // --- register request `05 <reg>` ---
  {
    const uint8_t request_payload[2] = {0x05, 0x11};
    FrameView frame{CMD_REG_READ, ADDR_VVM300, request_payload,
                    sizeof(request_payload)};
    uint8_t register_number = 0;
    CHECK(parse_register_request(frame, &register_number) &&
          register_number == 0x11);
    FrameView wrong_command_frame{CMD_STATUS, ADDR_VVM300, request_payload,
                                  sizeof(request_payload)};
    CHECK(!parse_register_request(wrong_command_frame, &register_number));
    const uint8_t wrong_prefix_payload[2] = {0x04, 0x11};
    FrameView wrong_prefix_frame{CMD_REG_READ, ADDR_VVM300,
                                 wrong_prefix_payload,
                                 sizeof(wrong_prefix_payload)};
    CHECK(!parse_register_request(wrong_prefix_frame, &register_number));
    FrameView short_request_frame{CMD_REG_READ, ADDR_VVM300, request_payload,
                                  1};
    CHECK(!parse_register_request(short_request_frame, &register_number));
    const uint8_t long_request_payload[3] = {0x05, 0x11, 0x00};
    FrameView long_request_frame{CMD_REG_READ, ADDR_VVM300,
                                 long_request_payload,
                                 sizeof(long_request_payload)};
    CHECK(!parse_register_request(
        long_request_frame,
        &register_number));  // a read carries exactly `05 <reg>`
  }

  // --- register pairing: node-bound, one answer, closed by a poll to another
  // node ---
  {
    const uint8_t answer_payload[1] = {0x00};
    FrameView answer{CMD_REG_READ, ADDR_HEAT_PUMP, answer_payload,
                     sizeof(answer_payload)};
    RegisterPairing pairing;
    uint8_t register_number = 0;

    pairing.request(0x11, ADDR_HEAT_PUMP);
    pairing.poll(ADDR_HEAT_PUMP);  // the node's next turn is its answer's exchange
    CHECK(pairing.answer(answer, &register_number) && register_number == 0x11);
    pairing.clear();
    CHECK(!pairing.answer(answer,
                          &register_number));  // consumed after one answer

    pairing.request(0x22, ADDR_HEAT_PUMP);
    pairing.poll(ADDR_RELAY);  // master moved on
    CHECK(!pairing.answer(answer, &register_number));

    pairing.request(0x33, ADDR_HEAT_PUMP);
    FrameView other_node_frame{CMD_REG_READ, ADDR_RELAY, answer_payload,
                               sizeof(answer_payload)};
    CHECK(
        !pairing.answer(other_node_frame,
                        &register_number));  // another node is not this answer

    pairing.clear();
    pairing.request(0x44, ADDR_HEAT_PUMP);
    FrameView wrong_command_frame{CMD_STATUS, ADDR_HEAT_PUMP, answer_payload,
                                  sizeof(answer_payload)};
    CHECK(!pairing.answer(wrong_command_frame, &register_number));
    CHECK(is_register_answer(answer, ADDR_HEAT_PUMP));
    CHECK(!is_register_answer(answer, ADDR_RELAY));
  }

  // --- hex parsing for the web raw-frame field ---
  {
    uint8_t output[8] = {0};
    CHECK(parse_hex_bytes("72 05 11", output, sizeof(output)) == 3);
    CHECK(output[0] == 0x72 && output[1] == 0x05 && output[2] == 0x11);
    CHECK(parse_hex_bytes("720511", output, sizeof(output)) == 3);
    CHECK(parse_hex_bytes("72 05 11 AB", output, sizeof(output)) == 4 &&
          output[3] == 0xAB);
    CHECK(parse_hex_bytes("7", output, sizeof(output)) ==
          0);  // odd digit count
    CHECK(parse_hex_bytes("7G", output, sizeof(output)) == 0);  // not hex
    CHECK(parse_hex_bytes("", output, sizeof(output)) == 0);    // nothing
    CHECK(parse_hex_bytes("00 11 22 33", output, 3) ==
          0);  // would overflow the buffer

    uint8_t frame[8] = {0x72, 0x00, 0xF9, 0x02, 0x05, 0x11};
    size_t frame_length = 0;
    CHECK(append_checksum(frame, 6, sizeof(frame), &frame_length) &&
          frame_length == 7 && frame[6] == 0x9D);
    uint8_t query[5] = {0x32, 0x00, 0xF9, 0x00};
    CHECK(append_checksum(query, 4, sizeof(query), &frame_length) &&
          frame_length == 5 && query[4] == 0xCB);
    CHECK(!append_checksum(frame, 8, sizeof(frame),
                           &frame_length));  // no room for the checksum
    CHECK(!append_checksum(frame, 0, sizeof(frame),
                           &frame_length));  // nothing to checksum

    uint8_t register_value = 0;
    CHECK(panel_register_value(0x40, &register_value) &&
          register_value == 0x06);
    CHECK(panel_register_value(0x44, &register_value) &&
          register_value == 0x68);
    CHECK(panel_register_value(0xBF, &register_value) &&
          register_value == 0x4B);
    CHECK(panel_register_value(0x41, &register_value) &&
          register_value == 0x00);
    CHECK(!panel_register_value(0x3F, &register_value));
    CHECK(!panel_register_value(0xC0, &register_value));
  }

  // --- RE 10 dense lower-branch inverse: captures, interpolation, and safety
  // bounds ---
  {
    uint16_t adc_count = 0;
    CHECK(re10_count_from_tenths(180, &adc_count) && adc_count == 0x01DE);
    const struct {
      int16_t celsius_tenths;
      uint16_t adc_count;
    } anchors[] = {
        {887, 0x0018},  // warm endpoint: captured 88.7 C
        {860, 0x0024},  // dense capture: 86.0 C
        {404, 0x0100},  // captured 40.4 C
        {215, 0x01B6},  // dense capture: 21.5 C
        {294, 0x015F},  // duplicate 29.4 C: deterministic lowest count
        {280, 0x0170},  // duplicate 28.0 C: deterministic lowest count
        {181, 0x01DC},  // duplicate 18.1 C: deterministic lowest count
        {179, 0x01DF},  // duplicate 17.9 C: deterministic lowest count
        {176, 0x01E3},  // duplicate 17.6 C: deterministic lowest count
        {154, 0x01FF},  // duplicate 15.4 C: deterministic lowest count
        {140, 0x0210},  // captured 14.0 C
        {-16, 0x02C9},  // 0x02C7/-1.5 C + round(3 * 1 / 2) toward 0x02CA/-1.7 C
        {-104, 0x0320},  // captured -10.4 C
        {-499, 0x03E0},  // captured -49.9 C
        {-790, 0x03EF},  // cold endpoint: captured -79.0 C
    };
    for (const auto& anchor : anchors) {
      adc_count = 0;
      CHECK(re10_count_from_tenths(anchor.celsius_tenths, &adc_count) &&
            adc_count == anchor.adc_count);
    }
    uint16_t previous_count = 0x03EF;
    for (int16_t celsius_tenths = -790; celsius_tenths <= 887;
         celsius_tenths++) {
      uint16_t current_count = 0;
      CHECK(re10_count_from_tenths(celsius_tenths, &current_count));
      CHECK(current_count >= 0x0018 && current_count <= 0x03EF);
      CHECK(
          current_count <=
          previous_count);  // increasing temperature never increases the count
      previous_count = current_count;
    }

    uint8_t report_data[4] = {0};
    CHECK(re10_encode_report(180, 0x05, 0x67, report_data));
    CHECK(report_data[0] == 0x05 && report_data[1] == 0x67 &&
          report_data[2] == 0x01 && report_data[3] == 0xDE);
    CHECK(re10_encode_report(180, 0x03, 0x5A, report_data));
    CHECK(report_data[0] == 0x03 && report_data[1] == 0x5A &&
          report_data[2] == 0x01 && report_data[3] == 0xDE);
    CHECK(re10_encode_report(215, 0x05, 0x67, report_data));
    CHECK(report_data[0] == 0x05 && report_data[1] == 0x67 &&
          report_data[2] == 0x01 && report_data[3] == 0xB6);

    adc_count = 0x1234;
    CHECK(!re10_count_from_tenths(888, &adc_count) &&
          adc_count == 0x1234);  // above 88.7 C
    CHECK(!re10_count_from_tenths(-791, &adc_count) &&
          adc_count == 0x1234);  // below -79.0 C
    CHECK(!re10_count_from_tenths(180, nullptr));
    const uint8_t sentinel[4] = {0xAA, 0xBB, 0xCC, 0xDD};
    uint8_t invalid_report[4] = {0xAA, 0xBB, 0xCC, 0xDD};
    CHECK(!re10_encode_report(888, 0x05, 0x67, invalid_report));
    CHECK(std::memcmp(invalid_report, sentinel, sizeof(invalid_report)) ==
          0);  // failure writes nothing
    CHECK(!re10_encode_report(180, 0x05, 0x67, nullptr));
  }

  // --- D4 clock answer: BCD yy mm dd hh mm ss + tail ---
  {
    uint8_t encoded_clock[7] = {0};
    encode_d4_clock(2026, 11, 24, 9, 5, 7, 2, encoded_clock);
    const uint8_t expected_clock[7] = {0x26, 0x11, 0x24, 0x09,
                                       0x05, 0x07, 0x02};
    for (int i = 0; i < 7; i++) CHECK(encoded_clock[i] == expected_clock[i]);

    uint8_t edge_clock[7] = {0};
    encode_d4_clock(2000, 1, 2, 0, 0, 0, 1,
                    edge_clock);  // BCD zeros, single digits
    CHECK(edge_clock[0] == 0x00 && edge_clock[1] == 0x01 &&
          edge_clock[2] == 0x02 && edge_clock[6] == 0x01);

    uint8_t bcd_max_clock[7] = {0};
    encode_d4_clock(2099, 99, 99, 23, 59, 59, 32,
                    bcd_max_clock);  // upper BCD digits
    CHECK(bcd_max_clock[0] == 0x99 && bcd_max_clock[1] == 0x99 &&
          bcd_max_clock[3] == 0x23 && bcd_max_clock[5] == 0x59);

    CHECK(d4_tail_byte(0, 3) == 3);  // 0 = auto: the day of week
    CHECK(d4_tail_byte(5, 3) == 5);  // configured override
  }

  if (failures == 0)
    std::printf("codec tests: all checks passed\n");
  else
    std::printf("codec tests: %d check(s) FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}

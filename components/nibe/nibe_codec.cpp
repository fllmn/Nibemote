#include "nibe_codec.h"

#include <stdio.h>

namespace esphome::nibe {

namespace {
uint16_t le16_(const uint8_t* data) {
  return static_cast<uint16_t>(data[0]) | (static_cast<uint16_t>(data[1]) << 8);
}
uint8_t bcd_encode_(uint8_t value) {
  return static_cast<uint8_t>(((value / 10) << 4) | (value % 10));
}

struct Re10Point {
  uint16_t count;
  int16_t tenths;
};
// Empirical LOWER-BRANCH lookup: 327 stable points from the continuous
// 2026-12-20 sweep (attempted 0x0018..0x03FA in steps of 3) plus 41 non-shared
// earlier anchors. Dashed rows and the unstable 0x0168 sample are excluded;
// numeric entries span 0x0018..0x03EF. Counts ascend while displayed
// temperature descends. Between points, temperature->count is rounded linear
// interpolation; duplicate temperatures return the lowest count. This is an
// empirical approximation, not a fitted NTC transfer law.
constexpr Re10Point RE10_LOWER_BRANCH_TABLE[] = {
    {0x0018, 887},  {0x001B, 880},  {0x001E, 873},  {0x0020, 869},
    {0x0021, 867},  {0x0024, 860},  {0x0027, 853},  {0x002A, 846},
    {0x002D, 839},  {0x0030, 833},  {0x0033, 826},  {0x0036, 819},
    {0x0038, 814},  {0x0039, 812},  {0x003C, 805},  {0x003E, 800},
    {0x003F, 798},  {0x0040, 795},  {0x0042, 790},  {0x0045, 784},
    {0x0048, 776},  {0x004B, 769},  {0x004E, 762},  {0x0051, 754},
    {0x0054, 747},  {0x0057, 740},  {0x005A, 732},  {0x005D, 724},
    {0x0060, 717},  {0x0063, 709},  {0x0066, 701},  {0x0069, 694},
    {0x006C, 686},  {0x006F, 678},  {0x0072, 670},  {0x0075, 662},
    {0x0078, 654},  {0x007B, 646},  {0x007E, 638},  {0x0080, 632},
    {0x0081, 630},  {0x0084, 622},  {0x0087, 613},  {0x008A, 605},
    {0x008D, 597},  {0x0090, 592},  {0x0093, 586},  {0x0096, 580},
    {0x0099, 575},  {0x009C, 569},  {0x009F, 563},  {0x00A2, 557},
    {0x00A5, 552},  {0x00A8, 546},  {0x00AB, 540},  {0x00AE, 534},
    {0x00B1, 528},  {0x00B4, 522},  {0x00B7, 516},  {0x00BA, 509},
    {0x00BD, 503},  {0x00C0, 497},  {0x00C3, 493},  {0x00C6, 489},
    {0x00C9, 485},  {0x00CC, 481},  {0x00CF, 476},  {0x00D0, 475},
    {0x00D2, 472},  {0x00D5, 468},  {0x00D8, 464},  {0x00DB, 459},
    {0x00DE, 455},  {0x00E0, 452},  {0x00E1, 451},  {0x00E4, 447},
    {0x00E7, 442},  {0x00EA, 438},  {0x00ED, 433},  {0x00EF, 430},
    {0x00F0, 429},  {0x00F3, 424},  {0x00F6, 419},  {0x00F9, 415},
    {0x00FC, 410},  {0x00FF, 405},  {0x0100, 404},  {0x0102, 401},
    {0x0105, 396},  {0x0108, 393},  {0x010B, 390},  {0x010E, 387},
    {0x0110, 385},  {0x0111, 384},  {0x0114, 381},  {0x0117, 378},
    {0x011A, 374},  {0x011D, 371},  {0x0120, 368},  {0x0123, 365},
    {0x0126, 361},  {0x0129, 358},  {0x012C, 355},  {0x012F, 351},
    {0x0130, 350},  {0x0132, 348},  {0x0135, 344},  {0x0138, 341},
    {0x013B, 337},  {0x013E, 334},  {0x0140, 332},  {0x0141, 330},
    {0x0144, 327},  {0x0147, 323},  {0x014A, 319},  {0x014D, 316},
    {0x0150, 312},  {0x0153, 308},  {0x0156, 305},  {0x0159, 301},
    {0x015C, 297},  {0x015F, 294},  {0x0160, 294},  {0x0162, 292},
    {0x0165, 290},  {0x016B, 285},  {0x016E, 282},  {0x0170, 280},
    {0x0171, 280},  {0x0174, 277},  {0x0177, 275},  {0x017A, 272},
    {0x017D, 269},  {0x0180, 267},  {0x0183, 264},  {0x0186, 261},
    {0x0189, 259},  {0x018C, 256},  {0x018F, 253},  {0x0190, 252},
    {0x0192, 250},  {0x0195, 247},  {0x0198, 245},  {0x019B, 242},
    {0x019E, 239},  {0x01A0, 237},  {0x01A1, 236},  {0x01A4, 233},
    {0x01A7, 230},  {0x01AA, 227},  {0x01AD, 224},  {0x01B0, 221},
    {0x01B3, 218},  {0x01B6, 215},  {0x01B9, 211},  {0x01BC, 208},
    {0x01BF, 205},  {0x01C0, 204},  {0x01C2, 202},  {0x01C5, 198},
    {0x01C8, 195},  {0x01CB, 193},  {0x01CE, 191},  {0x01D0, 190},
    {0x01D1, 189},  {0x01D4, 187},  {0x01D7, 185},  {0x01D8, 184},
    {0x01DA, 183},  {0x01DC, 181},  {0x01DD, 181},  {0x01DE, 180},
    {0x01DF, 179},  {0x01E0, 179},  {0x01E2, 177},  {0x01E3, 176},
    {0x01E4, 176},  {0x01E6, 174},  {0x01E8, 173},  {0x01E9, 172},
    {0x01EC, 170},  {0x01EF, 167},  {0x01F0, 166},  {0x01F2, 165},
    {0x01F5, 163},  {0x01F8, 160},  {0x01FB, 158},  {0x01FE, 155},
    {0x01FF, 154},  {0x0200, 154},  {0x0201, 153},  {0x0204, 150},
    {0x0207, 148},  {0x020A, 145},  {0x020D, 143},  {0x0210, 140},
    {0x0213, 137},  {0x0216, 135},  {0x0219, 132},  {0x021C, 129},
    {0x021F, 126},  {0x0222, 123},  {0x0225, 121},  {0x0228, 118},
    {0x022B, 115},  {0x022E, 112},  {0x0230, 110},  {0x0231, 109},
    {0x0234, 106},  {0x0237, 103},  {0x023A, 99},   {0x023D, 96},
    {0x0240, 94},   {0x0243, 92},   {0x0246, 90},   {0x0249, 88},
    {0x024C, 86},   {0x024F, 84},   {0x0252, 82},   {0x0255, 80},
    {0x0258, 78},   {0x025B, 76},   {0x025E, 74},   {0x0261, 72},
    {0x0264, 70},   {0x0267, 67},   {0x026A, 65},   {0x026D, 63},
    {0x0270, 60},   {0x0273, 58},   {0x0276, 56},   {0x0279, 53},
    {0x027C, 51},   {0x027F, 48},   {0x0282, 46},   {0x0285, 43},
    {0x0288, 40},   {0x028B, 38},   {0x028E, 35},   {0x0291, 32},
    {0x0294, 29},   {0x0297, 26},   {0x029A, 24},   {0x029D, 21},
    {0x02A0, 18},   {0x02A3, 14},   {0x02A6, 11},   {0x02A9, 8},
    {0x02AC, 5},    {0x02AF, 2},    {0x02B2, -2},   {0x02B5, -3},
    {0x02B8, -5},   {0x02BB, -7},   {0x02BE, -9},   {0x02C0, -10},
    {0x02C1, -11},  {0x02C4, -13},  {0x02C7, -15},  {0x02CA, -17},
    {0x02CD, -20},  {0x02D0, -22},  {0x02D3, -24},  {0x02D6, -27},
    {0x02D9, -29},  {0x02DC, -32},  {0x02DF, -34},  {0x02E0, -35},
    {0x02E2, -37},  {0x02E5, -40},  {0x02E8, -42},  {0x02EB, -45},
    {0x02EE, -48},  {0x02EF, -49},  {0x02F1, -51},  {0x02F4, -54},
    {0x02F7, -57},  {0x02FA, -60},  {0x02FD, -64},  {0x0300, -67},
    {0x0303, -70},  {0x0306, -74},  {0x0309, -77},  {0x030C, -81},
    {0x030F, -84},  {0x0310, -86},  {0x0312, -88},  {0x0315, -92},
    {0x0318, -96},  {0x031B, -100}, {0x031E, -103}, {0x0320, -104},
    {0x0321, -105}, {0x0324, -108}, {0x0327, -110}, {0x032A, -112},
    {0x032D, -115}, {0x0330, -118}, {0x0333, -120}, {0x0336, -123},
    {0x0339, -126}, {0x033C, -129}, {0x033F, -132}, {0x0342, -135},
    {0x0345, -139}, {0x0348, -142}, {0x034B, -146}, {0x034E, -149},
    {0x0351, -153}, {0x0354, -157}, {0x0357, -161}, {0x035A, -165},
    {0x035D, -169}, {0x0360, -174}, {0x0363, -178}, {0x0366, -183},
    {0x0369, -188}, {0x036C, -194}, {0x036F, -199}, {0x0372, -207},
    {0x0375, -210}, {0x0378, -213}, {0x037B, -216}, {0x037E, -220},
    {0x0381, -223}, {0x0384, -227}, {0x0387, -231}, {0x038A, -235},
    {0x038D, -239}, {0x0390, -244}, {0x0393, -249}, {0x0396, -254},
    {0x0399, -259}, {0x039C, -265}, {0x039F, -271}, {0x03A2, -278},
    {0x03A5, -284}, {0x03A8, -292}, {0x03AB, -300}, {0x03AE, -308},
    {0x03B1, -312}, {0x03B4, -317}, {0x03B7, -323}, {0x03BA, -328},
    {0x03BD, -335}, {0x03C0, -342}, {0x03C3, -349}, {0x03C6, -358},
    {0x03C9, -367}, {0x03CC, -378}, {0x03CF, -389}, {0x03D0, -394},
    {0x03D2, -403}, {0x03D5, -418}, {0x03D8, -436}, {0x03DB, -456},
    {0x03DC, -464}, {0x03DE, -481}, {0x03E0, -499}, {0x03E1, -510},
    {0x03E4, -545}, {0x03E7, -590}, {0x03E8, -607}, {0x03EA, -647},
    {0x03EC, -695}, {0x03ED, -723}, {0x03EE, -755}, {0x03EF, -790},
};
constexpr size_t RE10_LOWER_BRANCH_POINT_COUNT =
    sizeof(RE10_LOWER_BRANCH_TABLE) / sizeof(RE10_LOWER_BRANCH_TABLE[0]);
}  // namespace

// Row-1 symbol strip: the panel's annunciators (docs/commands.md). The
// `confirmed` flag records panel-observed confidence; the unmapped bits stay
// visible for the web experiment table.
const SymbolBit SYMBOL_BITS[] = {
    {0, 7, SYM_COMPRESSOR_RUNNING, "compressor running", "compressor_running",
     true},
    {0, 6, SYM_FAN_A, "fan speed A", "fan_speed_a", true},
    {0, 5, SYM_FAN_B, "fan speed B", "fan_speed_b", true},
    {0, 4, SYM_NONE, "?", "", false},
    {0, 3, SYM_NONE, "?", "", false},
    {0, 2, SYM_NONE, "?", "", false},
    {0, 1, SYM_NONE, "?", "", false},
    {0, 0, SYM_NONE, "?", "", false},
    {1, 7, SYM_HOT_WATER, "extra hot water", "hot_water", true},
    {1, 6, SYM_HOT_WATER_A, "hw A (3h)", "hot_water_a", true},
    {1, 5, SYM_HOT_WATER_B, "hw B (periodic)", "hot_water_b", false},
    {1, 4, SYM_NONE, "?", "", false},
    {1, 3, SYM_NONE, "?", "", false},
    {1, 2, SYM_NONE, "?", "", false},
    {1, 1, SYM_NONE, "?", "", false},
    {1, 0, SYM_NONE, "?", "", false},
    {2, 7, SYM_PUMP, "pump", "pump", true},
    {2, 6, SYM_NONE, "?", "", false},
    {2, 5, SYM_NONE, "?", "", false},
    {2, 4, SYM_NONE, "?", "", false},
    {2, 3, SYM_HEATING, "heating system", "heating", true},
    {2, 2, SYM_NONE, "?", "", false},
    {2, 1, SYM_NONE, "? (addition heater?)", "", false},
    {2, 0, SYM_DEFROST, "defrost", "defrost", true},
};
const size_t SYMBOL_BIT_COUNT = sizeof(SYMBOL_BITS) / sizeof(SYMBOL_BITS[0]);

std::string latin1_to_utf8(const uint8_t* data, size_t length) {
  std::string text;
  if (data == nullptr) {
    return text;
  }
  text.reserve(length + 4);
  for (size_t byte_index = 0; byte_index < length && data[byte_index] != 0;
       byte_index++) {
    const uint8_t byte = data[byte_index];
    if (byte < 0x80) {
      text.push_back(static_cast<char>(byte));
    } else {
      text.push_back(static_cast<char>(0xC0 | (byte >> 6)));
      text.push_back(static_cast<char>(0x80 | (byte & 0x3F)));
    }
  }
  return text;
}

uint32_t decode_symbol_bits(const uint8_t* data, size_t length) {
  uint32_t flags = 0;
  if (data == nullptr) {
    return flags;
  }
  for (size_t symbol_index = 0; symbol_index < SYMBOL_BIT_COUNT;
       symbol_index++) {
    const SymbolBit& entry = SYMBOL_BITS[symbol_index];
    if (entry.flag == SYM_NONE || entry.byte >= length) {
      continue;
    }
    if ((data[entry.byte] >> entry.bit) & 1u) {
      flags |= symbol_mask(entry.flag);
    }
  }
  return flags;
}

void describe_symbol_state(uint32_t flags, char* output, size_t length) {
  if (output == nullptr || length == 0) {
    return;
  }
  const bool running = (flags & symbol_mask(SYM_COMPRESSOR_RUNNING)) != 0;
  const bool fan_a = (flags & symbol_mask(SYM_FAN_A)) != 0;
  const bool fan_b = (flags & symbol_mask(SYM_FAN_B)) != 0;
  const char* fan = fan_a && fan_b
                        ? "fan A+B"
                        : (fan_a ? "fan A" : (fan_b ? "fan B" : nullptr));
  if (fan != nullptr) {
    snprintf(output, length, "%s / %s", running ? "running" : "off", fan);
  } else {
    snprintf(output, length, "%s", running ? "running" : "off");
  }
}

bool f2025_word(const FrameView& frame, uint8_t index, int16_t* raw) {
  size_t byte_offset = static_cast<size_t>(index) * 2;
  if (raw == nullptr || frame.data == nullptr || byte_offset + 2 > frame.len) {
    return false;
  }
  *raw = static_cast<int16_t>(le16_(&frame.data[byte_offset]));
  return true;
}

float celsius_from_tenths(int16_t raw) {
  return static_cast<float>(raw) / 10.0f;
}

bool re10_count_from_tenths(int16_t celsius_tenths, uint16_t* count) {
  if (count == nullptr || RE10_LOWER_BRANCH_POINT_COUNT == 0) {
    return false;
  }
  if (celsius_tenths > RE10_LOWER_BRANCH_TABLE[0].tenths ||
      celsius_tenths <
          RE10_LOWER_BRANCH_TABLE[RE10_LOWER_BRANCH_POINT_COUNT - 1].tenths) {
    return false;
  }
  for (size_t point_index = 0; point_index < RE10_LOWER_BRANCH_POINT_COUNT;
       point_index++) {
    const Re10Point& warmer_point = RE10_LOWER_BRANCH_TABLE[point_index];
    if (celsius_tenths == warmer_point.tenths) {
      *count = warmer_point.count;
      return true;
    }
    if (point_index + 1 >= RE10_LOWER_BRANCH_POINT_COUNT) {
      break;
    }
    const Re10Point& cooler_point = RE10_LOWER_BRANCH_TABLE[point_index + 1];
    if (celsius_tenths < warmer_point.tenths &&
        celsius_tenths > cooler_point.tenths) {
      const int32_t warmer_count = warmer_point.count;
      const int32_t cooler_count = cooler_point.count;
      const int32_t warmer_tenths = warmer_point.tenths;
      const int32_t cooler_tenths = cooler_point.tenths;
      const int32_t numerator =
          (cooler_count - warmer_count) * (warmer_tenths - celsius_tenths);
      const int32_t denominator = warmer_tenths - cooler_tenths;
      *count = static_cast<uint16_t>(
          warmer_count + (numerator + denominator / 2) / denominator);
      return true;
    }
  }
  return false;
}

bool re10_encode_report(int16_t celsius_tenths, uint8_t id, uint8_t relay,
                        uint8_t output[4]) {
  if (output == nullptr) {
    return false;
  }
  uint16_t count = 0;
  if (!re10_count_from_tenths(celsius_tenths, &count)) {
    return false;
  }
  output[0] = id;
  output[1] = relay;
  output[2] = static_cast<uint8_t>(count >> 8);
  output[3] = static_cast<uint8_t>(count & 0xFF);
  return true;
}

bool f2025_register(const FrameView& frame, uint8_t offset, bool is_signed,
                    float scale, float* value) {
  if (value == nullptr || frame.data == nullptr ||
      static_cast<size_t>(offset) + 2 > frame.len) {
    return false;
  }
  uint16_t raw = le16_(&frame.data[offset]);
  *value = (is_signed ? static_cast<float>(static_cast<int16_t>(raw))
                      : static_cast<float>(raw)) *
           scale;
  return true;
}

bool parse_register_request(const FrameView& frame, uint8_t* register_number) {
  if (register_number == nullptr || frame.data == nullptr ||
      frame.cmd != CMD_REG_READ || frame.len != 2 ||
      frame.data[0] != REG_PREFIX) {
    return false;
  }
  *register_number = frame.data[1];
  return true;
}

bool is_register_answer(const FrameView& frame, uint16_t expected_address) {
  return frame.cmd == CMD_REG_READ && frame.sender == expected_address;
}

uint8_t d4_tail_byte(uint8_t configured, uint8_t day_of_week) {
  return configured != 0 ? configured : day_of_week;
}

// The real display's register block, captured from ../nibemote/captures:
// constant across every capture, 128 bytes for registers 0x40..0xBF. The master
// sweeps it at startup.
static constexpr uint8_t PANEL_REGS[128] = {
    0x06, 0x00, 0x00, 0x00, 0x68, 0x77, 0xD7, 0x00, 0x01, 0x00, 0x00, 0x00,
    0x06, 0x00, 0x00, 0x00, 0x68, 0x77, 0xD7, 0x00, 0x01, 0x00, 0x00, 0x00,
    0x13, 0x00, 0x00, 0x00, 0x66, 0x77, 0xD7, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0xD1, 0xD0, 0xE0, 0x4B,
};

bool panel_register_value(uint8_t register_number, uint8_t* value) {
  if (value == nullptr || register_number < 0x40 || register_number > 0xBF) {
    return false;
  }
  *value = PANEL_REGS[register_number - 0x40];
  return true;
}

size_t parse_hex_bytes(const char* text, uint8_t* output, size_t capacity) {
  if (text == nullptr || output == nullptr) {
    return 0;
  }
  size_t byte_count = 0;
  int high_nibble = -1;
  for (; *text != 0; text++) {
    const char ch = *text;
    int digit_value;
    if (ch >= '0' && ch <= '9') {
      digit_value = ch - '0';
    } else if (ch >= 'a' && ch <= 'f') {
      digit_value = ch - 'a' + 10;
    } else if (ch >= 'A' && ch <= 'F') {
      digit_value = ch - 'A' + 10;
    } else if (ch == ' ') {
      continue;
    } else {
      return 0;  // not hex
    }
    if (high_nibble < 0) {
      high_nibble = digit_value;
    } else {
      if (byte_count >= capacity) {
        return 0;  // would overflow the caller's buffer
      }
      output[byte_count++] =
          static_cast<uint8_t>((high_nibble << 4) | digit_value);
      high_nibble = -1;
    }
  }
  return high_nibble < 0 ? byte_count
                         : 0;  // an odd digit count is not a byte string
}

bool append_checksum(uint8_t* frame, size_t length, size_t capacity,
                     size_t* output_length) {
  if (frame == nullptr || output_length == nullptr || length == 0 ||
      length + 1 > capacity) {
    return false;
  }
  frame[length] = checksum8(frame, length);
  *output_length = length + 1;
  return true;
}

void encode_d4_clock(uint16_t year, uint8_t month, uint8_t day, uint8_t hour,
                     uint8_t minute, uint8_t second, uint8_t tail,
                     uint8_t output[7]) {
  output[0] = bcd_encode_(static_cast<uint8_t>(year % 100));
  output[1] = bcd_encode_(month);
  output[2] = bcd_encode_(day);
  output[3] = bcd_encode_(hour);
  output[4] = bcd_encode_(minute);
  output[5] = bcd_encode_(second);
  output[6] = tail;
}

}  // namespace esphome::nibe

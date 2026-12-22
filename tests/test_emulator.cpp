// Plain-C++ tests for the own-slot emulator policy module: the master-push
// answer matrix per node profile, the data[1] source, and the push receipts.
// Capability config goes through the TxPolicy module the emulator delegates to.
#include <cstdio>
#include <cstring>

#include "nibe_emulator.h"

using namespace esphome::nibe;

namespace {

int failures = 0;
#define CHECK(condition)                                               \
  do {                                                                 \
    if (!(condition)) {                                                \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
      failures++;                                                      \
    }                                                                  \
  } while (0)

/// An emulator plus the policy it delegates its capability gates to.
struct Rig {
  TxPolicy policy;
  NodeEmulator emulator;
  explicit Rig(const NodeProfile& profile)
      : policy(profile), emulator(profile, policy) {}
};

const uint8_t NO_PAYLOAD[1] = {0};

FrameView master_frame(uint8_t cmd, const uint8_t* data = NO_PAYLOAD,
                       uint8_t len = 0) {
  return FrameView{cmd, ADDR_VVM300, data, len};
}

void test_menu_reply_matrix() {
  Rig panel(PANEL_PROFILE);
  panel.policy.set_menu_reply(true);
  const FrameView menu = master_frame(CMD_MENU2);

  CHECK(panel.emulator.on_master_frame(menu, true, true, nullptr, 0)
            .queue_menu_reply);
  CHECK(!panel.emulator.on_master_frame(menu, true, false, nullptr, 0)
             .queue_menu_reply);  // unarmed: the TX gate refuses
  CHECK(!panel.emulator.on_master_frame(menu, false, true, nullptr, 0)
             .queue_menu_reply);  // not our slot
  const FrameView other_sender{CMD_MENU2, ADDR_HEAT_PUMP, NO_PAYLOAD, 0};
  CHECK(!panel.emulator.on_master_frame(other_sender, true, true, nullptr, 0)
             .queue_menu_reply);
  const FrameView other_cmd = master_frame(CMD_KEEPALIVE);
  CHECK(!panel.emulator.on_master_frame(other_cmd, true, true, nullptr, 0)
             .queue_menu_reply);

  Rig disabled(PANEL_PROFILE);  // config opt-in off
  CHECK(!disabled.emulator.on_master_frame(menu, true, true, nullptr, 0)
             .queue_menu_reply);

  // the room-unit profile has no menu-reply capability: default-deny even when
  // the config asks for it
  Rig room(ROOM_UNIT_PROFILE);
  room.policy.set_menu_reply(true);
  CHECK(!room.policy.menu_reply_enabled());
  CHECK(!room.emulator.on_master_frame(menu, true, true, nullptr, 0)
             .queue_menu_reply);
}

void test_clock_reply_matrix() {
  Rig panel(PANEL_PROFILE);
  panel.policy.set_clock_reply(true);
  const FrameView clock_query = master_frame(CMD_CLOCK);

  CHECK(panel.emulator.needs_clock(clock_query, true, true));
  CHECK(!panel.emulator.needs_clock(clock_query, true, false));  // unarmed
  CHECK(!panel.emulator.needs_clock(clock_query, false, true));  // not our slot
  CHECK(!panel.emulator.needs_clock(master_frame(CMD_MENU2), true, true));

  ClockFields fields;
  fields.valid = true;
  fields.year = 2026;
  fields.month = 12;
  fields.day = 21;
  fields.hour = 22;
  fields.minute = 30;
  fields.second = 15;
  fields.day_of_week = 1;  // Sunday

  // auto tail (0): the day of week
  panel.emulator.set_d4_tail(0);
  EmulatorDecisions d =
      panel.emulator.on_master_frame(clock_query, true, true, &fields, 0);
  CHECK(d.queue_clock_reply && !d.clock_invalid);
  uint8_t expected[7];
  encode_d4_clock(2026, 12, 21, 22, 30, 15, d4_tail_byte(0, 1), expected);
  CHECK(std::memcmp(d.clock_data, expected, 7) == 0);
  CHECK(d.clock_data[6] == 1);  // Sunday=1

  // configured tail override wins
  panel.emulator.set_d4_tail(0x05);
  d = panel.emulator.on_master_frame(clock_query, true, true, &fields, 0);
  CHECK(d.queue_clock_reply && d.clock_data[6] == 0x05);

  // no clock read (nullptr) or an invalid clock: refused, not answered
  d = panel.emulator.on_master_frame(clock_query, true, true, nullptr, 0);
  CHECK(d.clock_invalid && !d.queue_clock_reply);
  fields.valid = false;
  d = panel.emulator.on_master_frame(clock_query, true, true, &fields, 0);
  CHECK(d.clock_invalid && !d.queue_clock_reply);

  // room unit: no clock-reply capability
  Rig room(ROOM_UNIT_PROFILE);
  room.policy.set_clock_reply(true);
  CHECK(!room.policy.clock_reply_enabled());
  CHECK(!room.emulator.needs_clock(clock_query, true, true));
  CHECK(!room.emulator.on_master_frame(clock_query, true, true, &fields, 0)
             .queue_clock_reply);
}

void test_register_answer_matrix() {
  Rig panel(PANEL_PROFILE);
  const uint8_t request[2] = {REG_PREFIX, 0x40};
  const FrameView read{CMD_REG_READ, ADDR_VVM300, request, sizeof(request)};

  uint8_t expected_value = 0;
  CHECK(panel_register_value(0x40, &expected_value));

  EmulatorDecisions d =
      panel.emulator.on_master_frame(read, true, true, nullptr, 0);
  CHECK(d.stage_answer && d.register_answer && !d.report_answer);
  CHECK(d.answer_cmd == CMD_REG_READ && d.answer_len == 3);
  CHECK(d.answer_data[0] == REG_PREFIX && d.answer_data[1] == 0x40 &&
        d.answer_data[2] == expected_value);
  CHECK(d.register_number == 0x40 && d.register_value == expected_value);

  // outside the panel's register block: no answer
  const uint8_t bad_request[2] = {REG_PREFIX, 0x10};
  const FrameView bad_read{CMD_REG_READ, ADDR_VVM300, bad_request,
                           sizeof(bad_request)};
  CHECK(!panel.emulator.on_master_frame(bad_read, true, true, nullptr, 0)
             .stage_answer);

  // not our slot, or unarmed: no answer
  CHECK(!panel.emulator.on_master_frame(read, false, true, nullptr, 0)
             .stage_answer);
  CHECK(!panel.emulator.on_master_frame(read, true, false, nullptr, 0)
             .stage_answer);

  // room unit: no register-answer capability
  Rig room(ROOM_UNIT_PROFILE);
  CHECK(!room.emulator.on_master_frame(read, true, true, nullptr, 0)
             .stage_answer);
}

void test_report_answer_matrix() {
  Rig room(ROOM_UNIT_PROFILE);
  room.policy.set_temp_probe(true);
  CHECK(room.policy.temperature_answer_enabled());
  const FrameView one_shot = master_frame(CMD_ONE_SHOT_33);

  // default report state: 18.0 C, id 0x05, setpoint 0x67, cmd 0x40
  uint8_t expected[4];
  CHECK(re10_encode_report(180, 0x05, 0x67, expected));
  EmulatorDecisions d =
      room.emulator.on_master_frame(one_shot, true, true, nullptr, 0);
  CHECK(d.stage_answer && d.report_answer && !d.register_answer);
  CHECK(d.answer_cmd == 0x40 && d.answer_len == 4);
  CHECK(std::memcmp(d.answer_data, expected, 4) == 0);
  CHECK(d.report_temp_tenths == 180);

  // a changed temperature is encoded from the live state
  CHECK(room.emulator.set_probe_temp_tenths(215));
  CHECK(re10_encode_report(215, 0x05, 0x67, expected));
  d = room.emulator.on_master_frame(one_shot, true, true, nullptr, 0);
  CHECK(d.stage_answer && std::memcmp(d.answer_data, expected, 4) == 0);

  // outside the empirical range: no answer, flagged for the log
  CHECK(room.emulator.set_probe_temp_tenths(-791));
  d = room.emulator.on_master_frame(one_shot, true, true, nullptr, 0);
  CHECK(!d.stage_answer && d.report_out_of_range);
  CHECK(d.report_temp_tenths == -791);

  // unarmed or not our slot: nothing
  CHECK(!room.emulator.on_master_frame(one_shot, true, false, nullptr, 0)
             .stage_answer);
  CHECK(!room.emulator.on_master_frame(one_shot, false, true, nullptr, 0)
             .stage_answer);

  // panel profile: no temperature-report capability
  Rig panel(PANEL_PROFILE);
  panel.policy.set_temp_probe(true);
  CHECK(!panel.policy.temperature_answer_enabled());
  CHECK(!panel.emulator.on_master_frame(one_shot, true, true, nullptr, 0)
             .stage_answer);
}

void test_request_byte_source() {
  Rig panel(PANEL_PROFILE);
  CHECK(panel.emulator.request_byte() == 0x88);  // the panel default relay byte
  CHECK(!panel.emulator.set_request_byte(0x42));  // independent: no alias
  CHECK(panel.emulator.request_byte() == 0x42);

  Rig room(ROOM_UNIT_PROFILE);
  CHECK(room.emulator.request_byte() == 0x67);  // the report setpoint default
  CHECK(room.emulator.set_request_byte(0x5A));  // aliases the report setpoint
  CHECK(room.emulator.request_byte() == 0x5A);
  CHECK(room.emulator.report_state().setpoint_byte == 0x5A);
  CHECK(room.emulator.report_state().temp_version ==
        1);                                     // a real change versions it
  CHECK(room.emulator.set_request_byte(0x5A));  // duplicate: still aliased
  CHECK(room.emulator.report_state().temp_version ==
        1);  // ...but not versioned again
}

void test_probe_temp_versioning() {
  Rig room(ROOM_UNIT_PROFILE);
  CHECK(room.emulator.set_probe_temp_tenths(215));
  CHECK(room.emulator.probe_temp_tenths() == 215);
  CHECK(room.emulator.report_state().temp_version == 1);
  CHECK(
      !room.emulator.set_probe_temp_tenths(215));  // duplicate: no version bump
  CHECK(room.emulator.report_state().temp_version == 1);
  CHECK(room.emulator.set_probe_temp_tenths(180));
  CHECK(room.emulator.report_state().temp_version == 2);

  Rig panel(PANEL_PROFILE);
  CHECK(!panel.emulator.set_probe_temp_tenths(215));  // capability off: ignored
  CHECK(panel.emulator.probe_temp_tenths() == 0);
}

void test_push_receipts() {
  Rig panel(PANEL_PROFILE);
  const FrameView row = master_frame(CMD_ROW_BASE + 1);

  // nothing armed: the tick is silent
  CHECK(panel.emulator.push_ack_tick(100000, 3000, true, false) ==
        NodeEmulator::PushAck::NONE);

  // a frame in our slot while emulating arms a receipt
  EmulatorDecisions d =
      panel.emulator.on_master_frame(row, true, true, nullptr, 1000);
  CHECK(!d.push_receipt_overflow);

  // not yet aged, or mid-burst, or unarmed: still silent
  CHECK(panel.emulator.push_ack_tick(1000 + PUSH_ACK_DELAY_US - 1, 3000, true,
                                     false) == NodeEmulator::PushAck::NONE);
  CHECK(panel.emulator.push_ack_tick(1000 + PUSH_ACK_DELAY_US, 1000, true,
                                     false) == NodeEmulator::PushAck::NONE);
  CHECK(panel.emulator.push_ack_tick(1000 + PUSH_ACK_DELAY_US, 3000, false,
                                     false) == NodeEmulator::PushAck::NONE);

  // aged and quiet: one receipt fires, then the ring is empty again
  CHECK(panel.emulator.push_ack_tick(1000 + PUSH_ACK_DELAY_US, 3000, true,
                                     false) == NodeEmulator::PushAck::ACK);
  CHECK(panel.emulator.push_ack_tick(1000 + 2 * PUSH_ACK_DELAY_US, 3000, true,
                                     false) == NodeEmulator::PushAck::NONE);

  // an owed answer turns the receipt into an ENQ
  panel.emulator.on_master_frame(row, true, true, nullptr, 2000);
  CHECK(panel.emulator.push_ack_tick(2000 + PUSH_ACK_DELAY_US, 3000, true,
                                     true) == NodeEmulator::PushAck::ENQ);

  // not our slot, or not emulating: no receipt is armed
  panel.emulator.on_master_frame(row, false, true, nullptr, 3000);
  panel.emulator.on_master_frame(row, true, false, nullptr, 3000);
  CHECK(panel.emulator.push_ack_tick(3000 + PUSH_ACK_DELAY_US, 3000, true,
                                     false) == NodeEmulator::PushAck::NONE);

  // the ring holds four receipts; the fifth push overflows
  for (int i = 0; i < 4; i++)
    CHECK(!panel.emulator.on_master_frame(row, true, true, nullptr, 4000 + i)
               .push_receipt_overflow);
  CHECK(panel.emulator.on_master_frame(row, true, true, nullptr, 5000)
            .push_receipt_overflow);
  // ...and firing one frees a slot again
  CHECK(panel.emulator.push_ack_tick(4000 + PUSH_ACK_DELAY_US, 3000, true,
                                     false) == NodeEmulator::PushAck::ACK);
  CHECK(!panel.emulator.on_master_frame(row, true, true, nullptr, 6000)
             .push_receipt_overflow);
}

void test_key_frame_grammar() {
  Rig panel(PANEL_PROFILE);
  uint8_t data[4];
  // panel: [key, value, 0, 0] for every key, knob included
  CHECK(panel.emulator.plan_key_frame(KEY_PLUS, 0x88, data));
  CHECK(data[0] == KEY_PLUS && data[1] == 0x88 && data[2] == 0 && data[3] == 0);
  CHECK(panel.emulator.plan_key_frame(KEY_KNOB, 127, data));
  CHECK(data[0] == KEY_KNOB && data[1] == 127 && data[2] == 0 && data[3] == 0);

  Rig room(ROOM_UNIT_PROFILE);
  // room-unit non-knob keys keep the panel grammar (value = the data[1] source)
  CHECK(room.emulator.plan_key_frame(KEY_PLUS, 0x67, data));
  CHECK(data[0] == KEY_PLUS && data[1] == 0x67 && data[2] == 0 && data[3] == 0);
  // room-unit knob frames share the report layout [id, setpoint, count_hi, lo]
  uint8_t expected[4];
  CHECK(re10_encode_report(180, KEY_KNOB, 0x67, expected));
  CHECK(room.emulator.plan_key_frame(KEY_KNOB, 0x67, data));
  CHECK(std::memcmp(data, expected, 4) == 0);
  // out-of-range temperature: the knob frame is refused...
  CHECK(room.emulator.set_probe_temp_tenths(-791));
  CHECK(!room.emulator.plan_key_frame(KEY_KNOB, 0x67, data));
  // ...but non-knob keys still plan (they carry no count)
  CHECK(room.emulator.plan_key_frame(KEY_PLUS, 0x67, data));
}

void test_knob_placement_policy() {
  Rig panel(PANEL_PROFILE);
  // panel: every explicit placement queues, duplicates included; the report
  // state is untouched (no setpoint alias)
  CHECK(panel.emulator.apply_knob_placement(100, true));
  CHECK(panel.emulator.apply_knob_placement(100, false));
  CHECK(panel.emulator.report_state().setpoint_byte == 0x67);
  CHECK(panel.emulator.report_state().temp_version == 0);

  Rig room(ROOM_UNIT_PROFILE);
  // room unit: the placement aliases the report setpoint; duplicates are
  // suppressed (a duplicate room-unit knob frame can win the bus)
  CHECK(room.emulator.apply_knob_placement(0x5A, true));
  CHECK(room.emulator.report_state().setpoint_byte == 0x5A);
  CHECK(room.emulator.report_state().temp_version == 1);
  CHECK(!room.emulator.apply_knob_placement(0x5A, false));
  CHECK(room.emulator.report_state().temp_version == 1);  // no version bump
  CHECK(room.emulator.apply_knob_placement(0x67, true));
  CHECK(room.emulator.report_state().setpoint_byte == 0x67);
  CHECK(room.emulator.request_byte() == 0x67);  // the shared data[1] source
}

void test_report_setpoint_write() {
  Rig panel(PANEL_PROFILE);
  CHECK(!panel.emulator.set_report_setpoint_byte(0x5A));       // capability off
  CHECK(panel.emulator.report_state().setpoint_byte == 0x67);  // untouched

  Rig room(ROOM_UNIT_PROFILE);
  CHECK(room.emulator.set_report_setpoint_byte(0x5A));
  CHECK(room.emulator.report_state().setpoint_byte == 0x5A);
  CHECK(room.emulator.request_byte() == 0x5A);  // the shared data[1] source
}

void test_plain_frame_decides_nothing_but_arms() {
  Rig panel(PANEL_PROFILE);
  panel.policy.set_menu_reply(true);
  panel.policy.set_clock_reply(true);
  const FrameView row = master_frame(CMD_ROW_BASE + 2);
  const EmulatorDecisions d =
      panel.emulator.on_master_frame(row, true, true, nullptr, 1000);
  CHECK(!d.queue_menu_reply && !d.queue_clock_reply && !d.clock_invalid);
  CHECK(!d.stage_answer && !d.report_out_of_range);
  CHECK(!d.push_receipt_overflow);
  // ...but the push receipt was armed (verified by the tick firing later)
  CHECK(panel.emulator.push_ack_tick(1000 + PUSH_ACK_DELAY_US, 3000, true,
                                     false) == NodeEmulator::PushAck::ACK);
}

}  // namespace

int main() {
  test_menu_reply_matrix();
  test_clock_reply_matrix();
  test_register_answer_matrix();
  test_report_answer_matrix();
  test_request_byte_source();
  test_probe_temp_versioning();
  test_key_frame_grammar();
  test_knob_placement_policy();
  test_report_setpoint_write();
  test_push_receipts();
  test_plain_frame_decides_nothing_but_arms();
  if (failures == 0)
    std::printf("emulator tests: all checks passed\n");
  else
    std::printf("emulator tests: %d check(s) FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}

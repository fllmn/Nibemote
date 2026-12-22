#include <initializer_list>
// Plain-C++ tests for the TX safety policy module: the full capability matrix
// (both profiles x config opt-ins x request kinds x the emulating() gate),
// with the refusal reason distinguishing capability-off from unarmed.
#include <cstdio>

#include "nibe_tx_policy.h"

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

/// The expected capability for one request kind, derived from the profile and
/// the resolved config — the same rules the Python schema enforces.
bool expected_capability(const NodeProfile& profile, const TxPolicy& policy,
                         TxRequest request) {
  switch (request) {
    case TxRequest::POLL_REPLY:
    case TxRequest::QUEUED_FRAME:
    case TxRequest::PUSH_RECEIPT:
      return true;
    case TxRequest::KEY:
    case TxRequest::KNOB:
      return profile.allow_key_controls && policy.key_controls_enabled();
    case TxRequest::REGISTER_READ:
    case TxRequest::STATE_QUERY:
      return profile.allow_panel_experiments;
    case TxRequest::RAW_FRAME:
      return profile.allow_raw_experiments;
    case TxRequest::ANNOUNCE:
      return profile.allow_content_request;
    case TxRequest::MENU_REPLY:
      return profile.allow_menu_reply && policy.menu_reply_enabled();
    case TxRequest::CLOCK_REPLY:
      return profile.allow_clock_reply && policy.clock_reply_enabled();
    case TxRequest::REGISTER_ANSWER:
      return profile.allow_register_answers;
    case TxRequest::TEMP_REPORT:
      return profile.allow_temperature_report &&
             policy.temperature_answer_enabled();
  }
  return false;
}

const TxRequest ALL_REQUESTS[] = {
    TxRequest::POLL_REPLY,  TxRequest::QUEUED_FRAME, TxRequest::PUSH_RECEIPT,
    TxRequest::KEY,         TxRequest::KNOB,         TxRequest::REGISTER_READ,
    TxRequest::STATE_QUERY, TxRequest::RAW_FRAME,    TxRequest::ANNOUNCE,
    TxRequest::MENU_REPLY,  TxRequest::CLOCK_REPLY,  TxRequest::REGISTER_ANSWER,
    TxRequest::TEMP_REPORT,
};

void check_matrix(const NodeProfile& profile, bool opt_ins_on) {
  TxPolicy policy(profile);
  policy.set_key_controls(opt_ins_on);
  policy.set_menu_reply(opt_ins_on);
  policy.set_clock_reply(opt_ins_on);
  policy.set_temp_probe(opt_ins_on);

  for (TxRequest request : ALL_REQUESTS) {
    const bool capability = expected_capability(profile, policy, request);
    CHECK(policy.capability_for(request) == capability);

    // capability first: a disabled capability is reported as such even when
    // the emulator is also unarmed (the historic call-site order)
    TxDecision off = policy.allow(request, false);
    if (capability) {
      CHECK(!off.allowed && off.refusal == TxRefusal::NOT_EMULATING);
    } else {
      CHECK(!off.allowed && off.refusal == TxRefusal::CAPABILITY_OFF);
    }

    TxDecision on = policy.allow(request, true);
    CHECK(on.allowed == capability);
    CHECK(on.refusal ==
          (capability ? TxRefusal::NONE : TxRefusal::CAPABILITY_OFF));
  }
}

void test_full_matrix() {
  for (bool opt_ins : {false, true}) {
    check_matrix(PANEL_PROFILE, opt_ins);
    check_matrix(ROOM_UNIT_PROFILE, opt_ins);
  }
}

void test_wire_mechanics_need_no_capability() {
  // The poll reply, queued-frame delivery and push receipts are gated by
  // emulating() alone — for both profiles, with every opt-in off.
  for (const NodeProfile* profile : {&PANEL_PROFILE, &ROOM_UNIT_PROFILE}) {
    TxPolicy policy(*profile);
    for (TxRequest request : {TxRequest::POLL_REPLY, TxRequest::QUEUED_FRAME,
                              TxRequest::PUSH_RECEIPT}) {
      CHECK(policy.capability_for(request));
      CHECK(policy.allow(request, true).allowed);
      TxDecision off = policy.allow(request, false);
      CHECK(!off.allowed && off.refusal == TxRefusal::NOT_EMULATING);
    }
  }
}

void test_room_unit_default_deny() {
  // The room-unit profile denies every panel-only behavior even when the
  // config opt-ins ask for them — the Python schema rejects the same combos.
  TxPolicy room(ROOM_UNIT_PROFILE);
  room.set_key_controls(true);
  room.set_menu_reply(true);
  room.set_clock_reply(true);
  room.set_temp_probe(true);

  CHECK(room.key_controls_enabled());  // captured grammar, opt-in per config
  CHECK(!room.menu_reply_enabled());
  CHECK(!room.clock_reply_enabled());
  CHECK(room.temperature_answer_enabled());  // the one room-unit behavior
  CHECK(!room.capability_for(TxRequest::REGISTER_READ));
  CHECK(!room.capability_for(TxRequest::STATE_QUERY));
  CHECK(!room.capability_for(TxRequest::RAW_FRAME));
  CHECK(!room.capability_for(TxRequest::REGISTER_ANSWER));
  CHECK(room.capability_for(TxRequest::ANNOUNCE));

  TxPolicy panel(PANEL_PROFILE);
  panel.set_menu_reply(true);
  panel.set_clock_reply(true);
  CHECK(panel.menu_reply_enabled());
  CHECK(panel.clock_reply_enabled());
  CHECK(!panel.temperature_answer_enabled());  // opt-in resolves against
                                               // capability
  CHECK(!panel.capability_for(TxRequest::TEMP_REPORT));
}

}  // namespace

int main() {
  test_full_matrix();
  test_wire_mechanics_need_no_capability();
  test_room_unit_default_deny();
  if (failures == 0)
    std::printf("tx policy tests: all checks passed\n");
  else
    std::printf("tx policy tests: %d check(s) FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}

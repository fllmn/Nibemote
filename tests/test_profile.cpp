// Plain-C++ policy matrix for immutable node profiles and config intent.
#include <cstdio>

#include "nibe_profile.h"

using namespace esphome::nibe;

static int failures = 0;
#define CHECK(condition)                                               \
  do {                                                                 \
    if (!(condition)) {                                                \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
      failures++;                                                      \
    }                                                                  \
  } while (0)

int main() {
  CHECK(resolve_key_controls(PANEL_PROFILE, true));
  CHECK(!resolve_key_controls(PANEL_PROFILE, false));
  CHECK(resolve_key_controls(ROOM_UNIT_PROFILE, true));
  CHECK(!resolve_key_controls(ROOM_UNIT_PROFILE, false));

  CHECK(resolve_menu_reply(PANEL_PROFILE, true));
  CHECK(!resolve_menu_reply(PANEL_PROFILE, false));
  CHECK(!resolve_menu_reply(ROOM_UNIT_PROFILE, true));
  CHECK(!resolve_menu_reply(ROOM_UNIT_PROFILE, false));

  CHECK(resolve_clock_reply(PANEL_PROFILE, true));
  CHECK(!resolve_clock_reply(PANEL_PROFILE, false));
  CHECK(!resolve_clock_reply(ROOM_UNIT_PROFILE, true));
  CHECK(!resolve_clock_reply(ROOM_UNIT_PROFILE, false));

  CHECK(!resolve_temperature_report(PANEL_PROFILE, true));
  CHECK(!resolve_temperature_report(PANEL_PROFILE, false));
  CHECK(resolve_temperature_report(ROOM_UNIT_PROFILE, true));
  CHECK(!resolve_temperature_report(ROOM_UNIT_PROFILE, false));

  CHECK(clamp_knob_placement(PANEL_PROFILE, -1) == 0);
  CHECK(clamp_knob_placement(PANEL_PROFILE, 256) == 255);
  CHECK(step_knob_placement(PANEL_PROFILE, 127, 1) == 139);
  CHECK(step_knob_placement(PANEL_PROFILE, 0, -1) == 0);
  CHECK(step_knob_placement(PANEL_PROFILE, 255, 1) == 255);

  CHECK(clamp_knob_placement(ROOM_UNIT_PROFILE, 0) == 90);
  CHECK(clamp_knob_placement(ROOM_UNIT_PROFILE, 255) == 103);
  CHECK(step_knob_placement(ROOM_UNIT_PROFILE, 103, -1) == 91);
  CHECK(step_knob_placement(ROOM_UNIT_PROFILE, 91, -1) == 90);
  CHECK(step_knob_placement(ROOM_UNIT_PROFILE, 90, -1) == 90);
  CHECK(step_knob_placement(ROOM_UNIT_PROFILE, 90, 1) == 102);
  CHECK(step_knob_placement(ROOM_UNIT_PROFILE, 102, 1) == 103);
  CHECK(step_knob_placement(ROOM_UNIT_PROFILE, 103, 1) == 103);

  // A value-initialized/unknown profile has no capabilities: config cannot
  // enable behavior.
  const NodeProfile unknown{};
  CHECK(!resolve_key_controls(unknown, true));
  CHECK(!resolve_menu_reply(unknown, true));
  CHECK(!resolve_clock_reply(unknown, true));
  CHECK(!resolve_temperature_report(unknown, true));
  CHECK(clamp_knob_placement(unknown, 200) == 0);
  CHECK(step_knob_placement(unknown, 200, 1) == 0);

  if (failures == 0)
    std::printf("profile tests: all checks passed\n");
  else
    std::printf("profile tests: %d check(s) FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}

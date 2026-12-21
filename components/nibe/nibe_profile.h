#pragma once

#include <stdint.h>

#include "nibe_protocol.h"

namespace esphome::nibe {

/// Identity selected when C++ is generated. The profile is immutable for the
/// firmware's lifetime.
enum class NodeKind : uint8_t { PANEL, ROOM_UNIT };

/// Capabilities are data, not mutable runtime switches. The shared engine
/// checks these before registering or answering a behavior; unknown behavior is
/// off in the room-unit profile.
struct NodeProfile {
  NodeKind kind;
  uint16_t address;
  const char* name;
  bool allow_content_request;
  bool allow_key_controls;
  bool allow_panel_experiments;
  bool allow_raw_experiments;
  bool allow_menu_reply;
  bool allow_register_answers;
  bool allow_clock_reply;
  bool allow_temperature_report;
  /// Interactive knob envelope and dial semantics. This is validated emulator
  /// policy, not a claim about the identical hardware's electrical limits.
  uint8_t knob_min;
  uint8_t knob_max;
  uint8_t knob_center;
  uint8_t knob_step;
};

inline constexpr NodeProfile PANEL_PROFILE{
    NodeKind::PANEL,
    ADDR_PANEL,
    "panel",
    true,   // content request
    true,   // key/knob controls (still opt-in per config)
    true,   // panel register/menu-state experiments
    true,   // raw web experiments (still arm-gated)
    true,   // menu reply
    true,   // panel register-block answers
    true,   // clock reply capability (still opt-in per config)
    false,  // RE 10 temperature report
    0,      // knob minimum
    255,    // knob maximum
    127,    // knob center: vertical
    12,     // knob detent step
};

inline constexpr NodeProfile ROOM_UNIT_PROFILE{
    NodeKind::ROOM_UNIT,
    ADDR_ROOM_UNIT,
    "room_unit",
    true,   // content request: observed at 00FA on 2026-12-17
    true,   // key/knob grammar captured; config keeps it opt-in
    false,  // panel register/menu-state experiments
    false,  // raw web experiments: arbitrary frames are not RE 10 grammar
    false,  // menu reply: not evidenced for the room unit
    false,  // panel register-block answers
    false,  // clock reply: owner fact for the RE 10
    true,   // RE 10 temperature report
    90,     // knob minimum: approved 17.0 C staging point (0x5A)
    103,    // knob maximum: approved 18.0 C baseline (0x67)
    103,    // knob center: 18.0 C room setpoint
    12,     // knob detent step: approximately 1.0 C
};

/// Resolve config intent against immutable profile capability in one place.
/// These are task-side policy helpers; the independent emulating() TX gate
/// still applies.
inline bool resolve_key_controls(const NodeProfile& profile, bool configured) {
  return profile.allow_key_controls && configured;
}
inline bool resolve_menu_reply(const NodeProfile& profile, bool configured) {
  return profile.allow_menu_reply && configured;
}
inline bool resolve_clock_reply(const NodeProfile& profile, bool configured) {
  return profile.allow_clock_reply && configured;
}
inline bool resolve_temperature_report(const NodeProfile& profile,
                                       bool configured) {
  return profile.allow_temperature_report && configured;
}
/// Clamp every interactive knob source to the selected firmware's envelope.
inline uint8_t clamp_knob_placement(const NodeProfile& profile, int position) {
  const int bounded =
      position < profile.knob_min
          ? profile.knob_min
          : (position > profile.knob_max ? profile.knob_max : position);
  return static_cast<uint8_t>(bounded);
}
/// Apply one signed detent and clamp at the envelope edges.
inline uint8_t step_knob_placement(const NodeProfile& profile, uint8_t current,
                                   int direction) {
  return clamp_knob_placement(
      profile, static_cast<int>(current) +
                   direction * static_cast<int>(profile.knob_step));
}

// Keep the wire identity and default-deny capability contract visible to the
// compiler.
static_assert(PANEL_PROFILE.kind == NodeKind::PANEL);
static_assert(PANEL_PROFILE.address == ADDR_PANEL);
static_assert(PANEL_PROFILE.allow_content_request);
static_assert(PANEL_PROFILE.allow_key_controls);
static_assert(PANEL_PROFILE.allow_panel_experiments);
static_assert(PANEL_PROFILE.allow_raw_experiments);
static_assert(PANEL_PROFILE.allow_menu_reply);
static_assert(PANEL_PROFILE.allow_register_answers);
static_assert(PANEL_PROFILE.allow_clock_reply);
static_assert(!PANEL_PROFILE.allow_temperature_report);
static_assert(ROOM_UNIT_PROFILE.kind == NodeKind::ROOM_UNIT);
static_assert(ROOM_UNIT_PROFILE.address == ADDR_ROOM_UNIT);
static_assert(ROOM_UNIT_PROFILE.allow_content_request);
static_assert(ROOM_UNIT_PROFILE.allow_key_controls);
static_assert(!ROOM_UNIT_PROFILE.allow_panel_experiments);
static_assert(!ROOM_UNIT_PROFILE.allow_raw_experiments);
static_assert(!ROOM_UNIT_PROFILE.allow_menu_reply);
static_assert(!ROOM_UNIT_PROFILE.allow_register_answers);
static_assert(!ROOM_UNIT_PROFILE.allow_clock_reply);
static_assert(ROOM_UNIT_PROFILE.allow_temperature_report);
static_assert(PANEL_PROFILE.knob_min <= PANEL_PROFILE.knob_center &&
              PANEL_PROFILE.knob_center <= PANEL_PROFILE.knob_max);
static_assert(ROOM_UNIT_PROFILE.knob_min <= ROOM_UNIT_PROFILE.knob_center &&
              ROOM_UNIT_PROFILE.knob_center <= ROOM_UNIT_PROFILE.knob_max);
static_assert(PANEL_PROFILE.knob_step > 0 && ROOM_UNIT_PROFILE.knob_step > 0);
static_assert(PANEL_PROFILE.knob_center == 127);
static_assert(ROOM_UNIT_PROFILE.knob_min == 90 &&
              ROOM_UNIT_PROFILE.knob_max == 103 &&
              ROOM_UNIT_PROFILE.knob_center == 103);
static_assert(PANEL_PROFILE.address != ROOM_UNIT_PROFILE.address);

}  // namespace esphome::nibe

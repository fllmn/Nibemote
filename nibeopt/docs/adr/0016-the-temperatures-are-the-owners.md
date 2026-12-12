# 0016 — The temperatures are the owner's, and the band is derived from them

Status: accepted (2026-12-12). Amends [0007](0007-target-and-floor.md) and
[0009](0009-mass-and-depth.md) by moving their constants out of the code.

## Context

The comfort geometry was four numbers in `CONFIG`: band 20.5–22.5 °C, target 21.5 °C,
floor 19.5 °C. They were set once, in November, from one mild evening of measurement,
and they are the only part of the model that describes the house rather than the pump.

On 2026-12-12 the room sensor was moved: off the wall by the fireplace, onto an outside
wall, further from the heat source. It now reads colder than the room it stands in, and
every comfort decision is made in that sensor's units. The controller did exactly what
it was told — a room that never reaches 21.5 °C is a room the plan cannot hold, so
`make_plan` returned an infeasible plan and `decide` fell back to the warmest offset.
Observed live at 17:00 that evening: room 18.78 °C, outdoor −2.1 °C, knob at 255
(offset +10, the end of the range), advisory *"plan cannot hold 18.6 C; using offset 10
instead"*. Nothing was broken. The numbers belonged to a sensor that had moved.

There is no sensor bias to fit. The alternative — a `room_offset` correction added to
every reading — would be a second, invisible set of numbers in the same units, and the
owner would still have no way to say "20.5 means 20.5, actually".

## Decision

Three helpers, read every tick by `pyscript/nibeopt.py` and turned into a `Comfort` by
`core.comfort_from_limits`:

| helper | means | default |
| --- | --- | --- |
| `input_number.nibeopt_target_c` | the temperature to hold | 21.5 |
| `input_number.nibeopt_temp_min` | the coldest the house may get — the floor a coast may reach, and a hard bound | 19.5 |
| `input_number.nibeopt_temp_max` | the warmest it may get, before the 1.0 K preheat allowance | 22.5 |

The band's lower edge, the one that governs normal operation, is **derived** as the
midpoint between the floor and the target rather than exposed as a fourth slider. With
the shipped numbers that is 20.5 °C — exactly the constant it replaces — and it keeps
the shape measured in [0007](0007-target-and-floor.md) when the target moves, without
inviting a band that is 0.1 K wide or inverted.

The three are clamped, not trusted: each is held inside 14.0–26.0 °C, the ceiling is
pushed up if it crosses the floor, and the target is kept at least 0.5 K inside both
edges. A missing helper falls back to the configured default. `pyscript.nibeopt_plan`
publishes `target_c`, `band_low`, `band_high` and `floor` as the geometry that actually
ran, so the clamped values are visible next to the sliders that produced them.

## Consequences

- The controls are wired to the tick, so they are not quarter-hour settings: the three
  temperatures carry a `@state_trigger` that replans under the price trigger's two-minute
  throttle (a drag emits a value per step, and the planner runs inline on the event loop),
  and the mode dropdown triggers unthrottled, because `off` and `shadow` exist to stop
  writes and must not wait for the cron that reads them.
- The comfort numbers are now the owner's, in the units the sensor reports. Moving the
  target moves the band bottom and the coast depth with it; the floor and the ceiling
  are independent.
- A sensor that reads cold no longer pushes the knob to its warm end: the owner lowers
  the target until the house is comfortable, and the plan gets a reachable band back.
- The economy of the controller changes with the sliders, and it is the owner's
  judgement, not the code's: a target 1 K below the measured band is a real comfort
  decision worth 1.0 SEK per kelvin-hour by the model's own weights.
- Nothing here can command the pump outside −10…+10, and nothing writes outside `act`.
  The sliders choose which offset the planner prefers, not what the actuator can do.
- Documented drift: `Comfort.floor` still defaults to 20.0 in the core, while the app
  and this ADR use 19.5. Any caller that constructs `Comfort()` directly — the tests do
  — is not describing this house. `comfort_from_limits` is now the supported way in.

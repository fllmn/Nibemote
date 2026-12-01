# 0009 — A bigger mass, a deeper coast, and three questions the comfort model was answering with one flag

Status: accepted (2026-12-01). Amends [0006](0006-band-is-a-filter-not-a-price.md),
[0007](0007-target-and-floor.md) and [0008](0008-graded-coast.md).

## Context

The owner asked for more deflection, with a reason: the house's thermal mass looks
bigger than the 24 h horizon, so a coast costs less comfort than the model claims and
should therefore be spent. `-2` was their read of a step with visible impact.

That is testable. Four days of recorder history were fitted — room, outdoor and the
knob — scoring night hours only, because a south-facing living room's afternoons are
solar gain rather than heating:

| capacity | time constant | night RMSE |
| --- | --- | --- |
| 6 kWh/K (the old value) | 26 h | 0.49 K |
| 10 kWh/K | 43 h | 0.43 K |
| 20 kWh/K | 87 h | 0.34 K |

Capacity and envelope are a ridge: every increase in C can be matched by one in UA,
so this does not *pin* the mass down (the room's own night-to-night spread is 0.46 K,
larger than the differences). What it does say, monotonically, is which side of 26 h
the truth is on. The owner's read survives the fit.

Raising the capacity alone went badly. At 12 kWh/K the plan became a **permanent
one-step setback**, 37.51 SEK with no moves at all; at 20 kWh/K a permanent −4/−2 at
22.96 SEK, half the cost of holding the curve. This is ADR-0007's ratchet returning
through the front door, and the reason is structural: with a time constant longer than
the horizon, the model has no interval in which the house repays the debt, so the debt
is free. Three separate questions had been sharing one "coasting" flag:

1. may the room dip below the band here? (a coast)
2. is being below the target free here? (the comfort price)
3. where does the plan leave the knob, and can the house live there?

## Decision

- **`room_capacity_kwh_per_k` 6 to 10** (time constant 43 h, above the 24 h horizon),
  inside the fit's preferred region without being its extreme. The envelope stays
  0.23 kW/K and the radiator law is untouched, so the steady-state anchor — 37.7 C of
  flow holds 21.8 C at 4.6 C outdoor, measured — does not move.
- **`expensive_steps` gains −4**, and stops there: at 37 C of curve flow, −4 commands
  29.5 C, which is the bottom of the curve's own range. A −5 would command 19.4 C at
  20 C outdoor.
- **`Comfort.cost` gains `charge_target`**, independent of `lower_limit`: a deep coast
  through a price peak is free below the target, a mild tilt is not. `None` keeps the
  old coupling for existing callers.
- **The band is judged on where the plan lives, not on the transient.** A new
  `_band_equilibrium` asks what temperature the offset the plan holds in band intervals
  would settle at, instead of reading the coldest point of the simulated trace. With a
  43 h time constant a correct coast is still recovering when the horizon ends, and the
  trace test made every deep coast look like living below the band — the flat setback
  then won on tier, not on price.
- **A tail guard**: the offset the plan leaves the knob on must settle at or above the
  floor, whatever the masks say.

Measured on the live Wednesday series, same prices and floor, both capacities:

| schedule | 6 kWh/K | 10 kWh/K |
| --- | --- | --- |
| hold the curve | 53.29, room 21.6 | 53.04, room 21.7 |
| permanent one step colder | 52.93, room 20.6 | 48.31, room 20.9 |
| **graded plan, chosen** | 46.11, room **19.7** | **43.69, room 20.4** |

The shipped plan: hold overnight, −1 from 07:00, **−4 from 16:00**, −1 after 20:45.
42.96 SEK live, 5.2 s per tick.

## Consequences

- The deeper coast is both cheaper and warmer than the setback it replaced, so the
  ratchet is beaten on cost, not just on a filter tier: 43.69 against 48.31 for a
  permanent −1 that leaves the house 0.5 K colder.
- On a day with no price structure the plan now holds the curve at every capacity
  tried (6, 10, 12 and 20 kWh/K). The target charge on mild intervals is what does it,
  which is the mechanism ADR-0008 could not supply on its own.
- The band's meaning changed subtly and that is worth remembering: it now constrains
  *where the plan sits*, not *what the room does on the way there*. The floor is still
  a hard bound on the trace, and the target charge prices the kelvins spent.
- The mass is still a fit, not a measurement, and one sensor in one room is a weak
  instrument. What would settle it: hold a known offset for six to twelve hours with
  the knob and read the decay — `pyscript.nibeopt_curve_offset` now records what was
  actually commanded, so the next four days of `act` are a better experiment than the
  four days behind us.
- Deep is capped at −4 for a hardware reason, not a comfort one. If the pump tolerates
  a lower flow setpoint, the ladder can grow, and the equilibrium machinery will
  already handle it.
- Per-tick cost went to 5.2 s from 3.5 s, spent on the equilibrium bisection; it is one
  evaluation per candidate rather than one per interval precisely to keep it there.

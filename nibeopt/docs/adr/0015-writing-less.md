# 0015 — Writing less, and measuring what the writing bought

Status: accepted (2026-12-10). Amends [0008](0008-graded-coast.md) and
[0011](0011-self-demotion.md).

## Context

The controller ran `act` for six days, 2026-12-05 to 2026-12-10, and was audited
against the recorder afterwards: 52 writes, 139 compressor hours, and one number that
made the rest of the review easy to write.

**The arbitrage was 0.00 SEK/kWh.** Runtime-weighted price 2.72 against a plain mean of
2.72 over 139 hours. The knob moved, the price curves had shape, and the compressor ran
in exactly the hours a flat duty cycle would have run in.

The write log says why the knob moved:

- **24 of 52 writes came within 90 minutes of the previous one**; the median gap was 101
  minutes, so half of the day's writes were chasing the other half.
- Three storms: 12-07 at 00:15, 00:30, 00:45, 01:00 and 01:15 alternating 128 ↔ 115
  (offsets 0 and −1); 12-08 at 10:45, 11:00, 11:15; 12-05 at 10:15, 10:30, 11:00.
- 117 of 138 hours were spent on offset 0 or −1. The mild tier was the controller, and
  it was measured to do nothing (see the amendment in
  [0008](0008-graded-coast.md)): 52 % duty on −1, the same as on 0.

Daily runtime tracked the weather and not the price: 9.8 h at 0 °C outdoor, 15.2 h at
−4.3 °C, on days with similar price spreads. Nothing in the log shows the plan failing;
it shows a plan whose moves were too small to change which hours the pump ran in, made
often enough to be worth counting.

## Decision

Three changes, each traceable to a number above.

- **No single step.** `decide` refuses a write whose target is one step further from the
  curve than the current offset (`|target| == 1` and `|target| > |current|`). Those are
  the 47.7 hours that moved nothing. Returning toward the curve is never refused.
- **A dwell and a gain.** `Plan.hold_cost` is the horizon priced with the knob left
  where it is, through the same `_simulate` as every candidate, so
  `hold_cost − plan.cost` is the plan's own claim about what the move is worth.
  Inside `min_dwell_s` (60 min) after a write, a change is written only if that gain
  exceeds `min_move_gain_sek` (1.0). Outside the dwell the gate does not apply. A
  release toward the curve is exempt from both: leaving the house cold because a timer
  says so is a worse failure than the flapping the timer exists to stop.
- **Publish the arbitrage.** The compressor's transitions are banked into two
  accumulators — the pump's minutes and the clock's — each priced at the tariff in force
  when the stretch began. `pyscript.nibeopt_arbitrage` is the day's plain mean minus the
  runtime-weighted mean, in SEK/kWh, with `pyscript.nibeopt_runtime_h` beside it. Under
  half an hour of runtime it reports `unknown`.

## Consequences

- The controller will sometimes sit on an offset it no longer likes, for up to an hour.
  That is the point: on the measured days the alternative was five writes in 75 minutes
  that ended where they started.
- The arbitrage number is now the headline, and it is the only number that can justify
  the controller's existence. `0.00` on a day with real price structure is a failure,
  whatever the plan chart looks like.
- The measurement is honest about its own gaps: time that could not be priced is counted
  in `skipped_h` and dropped from both means rather than priced at zero, and a reload
  loses at most the stretch since the last transition.
- `electric_kw` (1.8) is an assumption, not a measurement: the plant is not metered. The
  SEK figure is published with that caveat in its attributes, and the SEK/kWh figure
  does not depend on it at all.
- A one-step deflection is now unreachable, which is also why `expensive_steps` starts at
  −2: a ladder with an unusable rung wastes a tick on every plan that reaches for it.

# 0017 — The hold is the anchor, and the sag was a clamp

Status: accepted (2026-12-12). Supersedes the sag half of
[0013](0013-the-sag-and-the-hold.md), amends [0008](0008-graded-coast.md) and
[0015](0015-writing-less.md), and closes the "fit the plant from accumulated
statistics" half of the open item that [0007](0007-target-and-floor.md) left.

## Context

The owner moved the room sensor to an outside wall, away from the fireplace. The offset
then pinned at the warm end, and the plan went flat: one constant offset for the whole
horizon, unmoved by a price curve with a 1.55x spread and a five-hour evening peak.
Three different explanations were available; only one of them was true.

**It was not the prices.** 24 h of live prices, priced through this planner with five
different comfort boxes, gave a flat plan every time:

| comfort box (target/min/max) | plan | cost |
| --- | --- | --- |
| 18.0 / 16.5 / 19.0 | `-2` for all 96 intervals | 97.79 |
| 20.0 / 18.0 / 22.5 | `-2` for all 96 | 121.28 |
| 19.5 / 18.4 / 20.5 | `-2` for all 96 | 114.09 |
| 19.0 / 17.5 / 20.0 | `-2` for all 96 | 101.42 |
| 20.5 / 18.4 / 22.0 | `-1` for all 96 | 141.12 |

**It was two anchors, both wrong.** Every candidate shape was drawn around offset 0 --
the pump's own curve -- so the non-peak intervals of a shaped candidate sat at 0, and on
a cold day offset 0 settles 2 K above the band. Each shaped candidate therefore paid the
band penalty for its own quiet hours and lost to a constant setback. And the sag floor
was anchored on the same curve: `equilibrium(curve) - 0.7`, which in cold weather sits
*above* the room, so `held_kw()` handed every offset from -3 down the curve's own output.
The model then claimed a deeper coast heats the house more:

| offset | room after 5 h (radiator law) | heat delivered | room (with the sag clamp) | heat delivered |
| --- | --- | --- | --- | --- |
| -2 | 19.02 | 5.01 kW | 19.02 | 5.01 kW |
| -3 | 18.74 | 4.42 kW | **19.61** | **6.25 kW** |
| -4 … -7 | 18.47 … 17.70 | 3.84 … 2.22 kW | **19.61** | **6.25 kW** |

That is not a policy any more, it is an artefact: with the room below the sag floor, depth
had no authority at all, and the planner could not express what the owner was asking for.

**And the sag was never a property of the house.** It was one measurement -- a -4 held for
4 h 45 on 2026-12-04, where the room gave 0.7 K and stopped -- written down as 7 kWh of
storage. Two things were wrong with the unit: measured as energy it moved silently
whenever the thermal capacity was refitted (the mass is a fit, not a measurement), and it
folded the machine's own controller into the plant, which is why the clamp behaved like a
hold on the curve.

## Decision

**The hold is the anchor.** `hold_step_model(target, outdoor)` bisects over the reachable
offsets for the one whose equilibrium holds the target -- the feedforward half of the
baseline. `make_plan` computes it at the horizon's mean outdoor temperature, publishes it
(`Plan.hold_step`, `Plan.hold_equilibrium`) and draws every candidate around it:

* constants `hold + d` for d in `ladder_steps` -- what a shaped plan has to beat;
* preheat/coast pairs: `hold - depth` through a deep stretch, `hold + preheat` for the
  lead before it, `hold` otherwise;
* the graded shape: `hold - depth` where the price is deep, `hold` everywhere else.

**The budget is kelvin, not kWh.** `PlanConfig.coast_max_drop_k` (2.0 K) replaces
`Plant.coast_sag_kwh`. It is the room below the hold's equilibrium that a coast may take
before the machine is assumed to stop it, per interval because the hold follows the
outdoor temperature. It is a policy constant in `PlanConfig`, not a plant property, so a
capacity refit cannot move it and the same budget means the same kelvin in a bigger house.

**Depth is a menu, and the interlock truncates it.** `coast_depths = (1..7)` below the
hold: seven steps is 13.3 K of flow, 28.5 C at -2.6 C outdoor, and the model has -7
landing 5.5 K below its own equilibrium, so a deep rung is a *dip* for a peak rather than
a place to live. Below `coast_min_outdoor_c` (-8 C) no candidate is allowed deeper than
`coast_depth_cold` (2), because a cold snap is not a coast and the first thing a deep
setback does on a cold night is take the house somewhere one horizon cannot bring it back
from.

**The baseline learns, slowly.** `hold_bias_update` integrates the plan's own prediction
error -- the room the last plan said we would be at against the room the sensor reports --
into a correction in steps, with a 0.15 K deadband, a 0.04 step per kelvin-hour gain and
a 3-step limit, persisted on `pyscript.nibeopt_hold_bias`. It runs only in `act`, only on
a prediction between five and thirty minutes old, and it moves in steps over days rather
than kelvin over a tick, so it corrects the model's bias (0.7-0.9 K at 1-3 C outdoor, and
the sensor move) without fighting the pump's own loop. This is the "prior knob settings
and outdoor history" half of the owner's request, in the smallest form that is
identifiable: the model gives the outdoor dependence, the integral gives the error.

**The claim is measured, not assumed.** Two additions exist purely to settle the descent
budget: `pyscript.nibeopt_stretch` records every held offset (how long, from what room, how
far it fell, at what outdoor), and the `pyscript.nibeopt_probe` service holds `hold - depth`
for up to six hours through the same guarded write path, in `act`, expiring on its own. Any
held offset -- planned, probed or turned by hand -- leaves the evidence behind.

## Consequences

- The flat line is gone. On the same prices and the owner's own box (18.0 / 16.5 / 19.0)
  the plan is now `hold -3` with a 19-interval coast six steps below it, 75.61 SEK against
  97.79 for the constant setback it used to choose.
- Depth is bounded by the budget and the floor, not by the thermal mass: the mass now
  decides how *fast* a coast spends its kelvin, which is the physically meaningful
  division and no longer a reason to under-coast a heavy house.
- A wider band is worth more than a deeper menu. The budget converts the band's width
  into storage -- 2 K of budget at 10 kWh/K is 20 kWh thermal -- which is why the
  preheat side has to be able to use the ceiling above the hold.
- The machine's push-back is now one number in one place, and the probe is how it gets
  replaced with a measurement. Until then the model is deliberately conservative in the
  direction that matters: the radiator law is what a coast is priced on, and the floor
  only ever *adds* heat.
- The fingerprint gains `drop`, `depth`, `pre`, `ladder` and `cold`, and `CORE_REV` moves
  to `2026-12-12a`, because the same prices and the same comfort numbers now produce a
  different plan.
- What this does not fix: the curve and envelope are still the hand-set fit from
  2026-12-01, and the sensor's new position is corrected by one integrated step
  correction rather than by a refit. A cold snap with the house watched, at two offsets,
  would settle both -- that is still the open item, and the stretch recorder is now what
  collects it.

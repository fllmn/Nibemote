# 0013 — A coast spends a sag, and the pump holds the room afterwards

> **Superseded in part by [0017](0017-the-hold-is-the-anchor.md).** The measurement this
> ADR records stands -- a -4 held for 4 h 45 gave the room 0.7 K and then held it -- and
> anchoring a coast on the machine's hold rather than on the plan's start room stands
> too. What does not stand is expressing it as `coast_sag_kwh` below the *curve's*
> equilibrium: measured in energy it moved with every capacity refit, and anchored on the
> curve it sat above the room in cold weather, where the model then claimed that a deeper
> offset heats the house more. It is now `PlanConfig.coast_max_drop_k`, kelvin below the
> hold, and the probe service replaces the single measurement with a repeatable one.


Status: accepted (2026-12-04). Amends [0009](0009-mass-and-depth.md) and
[0006](0006-band-is-a-filter-not-a-price.md).

## Context

On 2026-12-04 the controller ran `act` for a full day and the plan was checked
against the house afterwards. It was not the day the model predicted.

The plan put the knob on −4 at 14:00 and left it there until 18:45. The pump
stopped at 13:46 and did not start again until 15:23 — 97 minutes of coast —
and then ran **continuously for 56 minutes, across the second-highest price of
the day** (6.91 SEK/kWh at 16:00), before falling quiet again.

> **Corrected 2026-12-04, the same evening.** That run was not the coast repaying
> itself. The panel was on `Varmvattentemperatur` for the afternoon and shows the
> tank falling 50.5 °C at 13:00 to 39.9 °C at 15:23, at which point the pump started
> charging it and stopped at 52.8 °C at 16:19:39 — matching the 56 minutes exactly.
> The coast had done its job; the peak consumption was hot water, a load the plan
> could not see and did not model. See
> [0014](0014-the-panel-as-a-read-channel.md). The sag below is what the room did,
> which is a separate question and still measured.
 The plan's own
trace, published at 14:00, had the living room at 21.16 °C by 20:45. The house
stopped at **21.79 °C**, held it from 16:30 onwards, and never went lower:

```
t      off   predicted   actual   pump
14:00   -4     22.49      22.49    off
15:23   -4     22.15      21.95    on     <- the hold begins
16:15   -4     21.88      21.95    on
16:30   -4     21.82      22.02    off
18:00   -4     21.44      21.79    off
20:45   -1     21.16      21.83    off
```

The rate of glide was right to within 0.13 K for two hours; the divergence
starts exactly when the room stops falling. Two more measurements pin it:

- Offset 0 held 22.3 °C overnight at 1–3 °C outdoor with about half duty.
- Offset −4 held 21.79 °C from 16:15 with about a third of the time running,
  and the machine's water return temperature spiking to 52–56 °C in bursts.

So the house gave about **0.7 K, seven kWh at 10 kWh/K, and then refused**.
The model had no such limit: `_simulate` ran the radiator law at the commanded
flow, where offset −4 at 1.5 °C outdoor settles at 16.9 °C, and with a 43 h time
constant four and a half hours of coast was worth 1.3 K and no more. The model
therefore believed it owned a glide the house would not sell, and priced the
four hours at −4 as free heat — including the four hours the pump spent holding
the room at the peak's price.

## Decision

**`Plant.coast_sag_kwh = 7.0` is the stored heat a coast may spend.**
`Plant.held_kw` returns the heat actually delivered: while the commanded offset
asks for less than the envelope loss, the room may fall until it has spent the
sag, and from there the interval is held at the loss. The hold is charged at
**that interval's price** and at the curve's COP, because that is what the pump
is doing.

- The floor is the machine's own hold — `equilibrium_room(curve flow)` for that
  interval, priced once for the whole plan — less the sag. **Absolute, not
  relative to where the plan starts.** The first cut anchored it to the start
  room and that was wrong in a way that took a day to see: if the room can only
  ever fall the sag below itself, preheating buys no extra coast, so the search
  never preheats and a controller that cannot profit from heating in a cheap
  hour has lost the only trade it has. On a 1.0/8.0/1.2 SEK fixture the two
  anchors are not a matter of taste:

  ```
  floor from the plan's start   0 0 0 0 0 -1 -1 -3 -3 -3 -3 -3 -1 -1   86.48
  floor from the machine's hold 0 0 0 +2 +2 +2 +2 -4 -4 -4 -4 -4  0  0   89.92
  ```

- **The preheat ladder had to widen to exploit it.** At offset +2 the plant
  delivers about 5.6 kW against a 4.6 kW loss — 0.1 K/h of refill — so four
  hours of +2 raises the house half a kelvin. `cheap_steps` now carries +4 and
  the leads are 4 h and 8 h, with the +1 K band allowance looking ahead the
  same 8 h, or the allowance expires half way through a preheat it generated.
  Same fixture: +4 over eight hours costs 83.01 and empties the peak.
- The sag is spent in **kWh**, not kelvin, so a refit of the capacity does not
  silently move it.
- The hold only applies while the curve could deliver more than the commanded
  offset. When the curve cannot hold the room either, the room is short of
  heat rather than coasting and no floor invents the difference: an
  under-heated house must never read as comfortable.
- Depth becomes a **rate control** — how fast the budget is spent — and the
  budget, not the depth, is what bounds a coast.

## Consequences

- **ADR-0009's claim that a bigger mass buys a deeper coast no longer holds**
  and its test now asserts a *longer* coast at a shallower depth instead. On the
  three-block fixture: 19 intervals of −1 at 6 kWh/K, 57 of −1 at 10 kWh/K.
- **ADR-0006's floor tier becomes a safety net rather than an operating mode.**
  Seven kWh from a room at 21.7 °C is 0.7 K, which lands inside the 20.5–22.5
  band. Plans only leave the band if the sag is larger than the band is wide.
- The plan now spends its budget where the price is highest rather than
  starting the deepest offset as early as the mask allows. Replayed on the real
  prices of 2026-12-04 the shape is unchanged (`−2` at the 08:00 peak and `−2`
  at the 16:00 peak, against `−4` at both before), and the predicted cost rises
  from 124.85 to 132.15 SEK because the earlier number was fiction.
- The predicted cost of a plan is now larger and honest. A day that shifts
  about an hour of runtime is worth about 8 SEK, not the 20–30 the old model
  implied, and the controller should be judged against that.
- **Residual, and named:** the model's own offset-0 equilibrium is 0.7–0.9 K
  below the measured house at 1–3 °C outdoor (21.39 predicted, 22.3 measured),
  and the hold inherits that bias: the plan will glide to about 20.7 °C where
  the house stops at 21.8. Two consequences, both on the record — the plan
  believes it has more slack than it does at the start of a plan, and it
  under-charges the hold when the house pins before the model says it will.
  The anchor was chosen deliberately (2026-12-04) because it is the only one
  under which preheat pays, and the fix is a refit of the curve or the
  envelope against the recorder, not another anchoring rule. Note also that no
  single curve shift reconciles the 1.5 °C anchor with the 4.6 °C one, which
  suggests the machine is holding a near-constant room of its own accord —
  room compensation — and that a static curve plus a radiator law can only
  approximate it.

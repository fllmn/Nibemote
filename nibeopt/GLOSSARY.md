# nibeopt

Vocabulary for price-aware control of a Nibe VVM300 through its front-panel knob.
Terms are about the controller and the actuator, not about the bus protocol; the
bus has its own glossary one level up.

## Actuator

**Curve offset**:
The controller's only output: an integer number of steps added to the heating
curve, shifting it vertically. Positive is a warmer curve.
_Avoid_: displace, förskjutning, K, setpoint

**Step**:
One unit of curve offset, and the only resolution the VVM300 acts on. One step
is worth 1.9 K of flow setpoint, measured on the machine: four steps moved the
flow setpoint from 30.1 to 37.7 C.
_Avoid_: detent, notch, unit, degree

**Encoder reading**:
The absolute 0-255 value the panel reports when the knob is turned, carried as
byte 1 of the knob key event. It is not an offset: 12.75 readings make one step,
so the reading is finer than the thing being controlled and only every fourth
offset lands on a whole reading.
_Avoid_: placement, position, value, knob position

**Base**:
The encoder reading that means offset 0: measured 128 on 2026-12-01. Base and
12.75 readings per step together decide the reachable step range, and base 128 is
what makes that range the pump's whole -10..+10.
_Avoid_: centre, middle, zero point

**Reachable range**:
The steps the encoder can express given base: with base 128 the full -10..+10,
because the encoder's 0-255 spans exactly the pump's range. A base off the middle
loses an end, which is why 128 is the number to calibrate for.
_Avoid_: limits, bounds, saturation

**Calibration**:
The one-off, human-supervised measurement of base, readings-per-step and kelvin
per step: navigate the emulated display to menu 2.2 for the offset, write known
encoder readings, and read the flow setpoint on menu 2.0 for the K value. It is
the only place display keys are pressed; it is not part of the control loop.
_Avoid_: trim, tuning, commissioning

## Control

**Plan**:
The planner's output for the whole horizon: one curve offset per interval plus
the room temperature it predicts. Re-planned every interval; only its first
offset is ever acted on.
_Avoid_: schedule, trajectory, profile

**Interval**:
15 minutes, aligned to the quarter hour. The price resolution, the planning
step, and the shortest possible time between knob writes.
_Avoid_: tick, slot, cycle

**Horizon**:
How far ahead the plan looks, 24 hours by default, truncated to whatever price
coverage exists. Beyond the horizon nothing is optimised.
_Avoid_: window, lookahead

**Predicted room temperature**:
The room temperature the plant model produces for a plan's offsets. It is a
model output, not a measurement, and every comfort decision is made on it.
_Avoid_: forecast, simulation, estimate

**Thermal mass**:
How much heat the house stores per kelvin, in kWh per K, and the half of the time
constant that is not the envelope. Fitted at 10 kWh/K against four days of
recorder history, which puts the time constant at 43 h — longer than the horizon,
which is why the model cannot be trusted to see a debt repaid inside one plan.
_Avoid_: inertia, capacitance, buffer

**Equilibrium temperature**:
The room temperature an offset holds steady: radiator output equal to envelope
loss. The answer to "where would the house end up", as opposed to where it is on
the way there. The comfort band is judged on it, because a plan that has not
finished recovering yet is still a plan that returns to the curve.
_Avoid_: steady state, target, settling point

**Comfort band**:
The soft interval the predicted room temperature should stay inside, 20.5-22.5 C
with the shipped numbers, extended upward by the preheat allowance when expensive
hours are due. Its top is the owner's ceiling; its bottom is derived as the midpoint
between the floor and the target, so it follows both. Judged on the intervals that
are *not* coasting, so a coast may dip below it.
_Avoid_: setpoint range, tolerance

**Target temperature**:
What the house is supposed to hold: 21.5 C by default, moved by
`input_number.nibeopt_target_c`. Being below it outside a coast costs 1.0 SEK per
kelvin per hour, which is what stops the cheapest plan from being "always as cold as
allowed". It is one of the three *temperature limits*.
_Avoid_: setpoint, reference, ideal

**Hold**:
The offset that holds the house on the target at the current outdoor temperature: the
model's bisection (`hold_step_model`) plus the slow measured correction, in steps. Every
candidate shape is drawn around it, so a plan reads as "hold here, then deviate for the
peak". It is not the same thing as _holding_ (not writing this interval).
_Avoid_: baseline, centre, mean offset, bias

**Bias**:
The slow integral of the plan's own prediction error, in steps, clamped to three and
persisted. The measured half of the hold: it corrects the model without a refit and
without fighting the pump's own controller.
_Avoid_: offset, correction factor, calibration

**Descent budget**:
How far below the hold's own equilibrium a coast may take the predicted room before the
machine is assumed to stop it: 2.0 K. It replaces the 7 kWh _sag_ (ADR-0017), is a policy
constant rather than a property of the house, and is what a _probe_ is run to measure.
_Avoid_: sag, storage, budget in kWh

**Probe**:
A deliberate held offset, `hold - depth` for up to six hours, written through the same
guarded script as a plan, to measure what the house does with it. It expires on its own
and every held offset -- probed or not -- is recorded as a _stretch_.
_Avoid_: test mode, experiment, manual override

**Stretch**:
One held offset and what came of it: how long it was held, the room it started at, how far
the room fell, at what outdoor temperature. The evidence the descent budget is argued from.
_Avoid_: episode, run, segment

**Coast**:
Running the knob below the hold, spending stored heat instead of electricity. Allowed for
as long as an expensive stretch lasts and down to the comfort floor, because that is what a
coast is for. Its depth is a menu (`hold - 1` to `hold - 7`), bounded by the descent budget
and the floor.
_Avoid_: setback, discharge, setback period

**Comfort floor**:
The hard bound a coast may reach: 19.5 C by default, moved by
`input_number.nibeopt_temp_min`. Outside a coast the band governs. A plan that
predicts going below the floor is not executed; the controller falls back to the
cheapest plan that does not, and says so.
_Avoid_: minimum, limit

**Temperature limits**:
The three numbers the owner sets from the heating page -- target, coldest allowed
(the floor), warmest allowed (the ceiling, which preheat may exceed by the allowance)
-- and the geometry derived from them by `comfort_from_limits`. They exist because
every comfort decision is made in the room sensor's units, and a sensor that reads a
kelvin cold would otherwise move the knob to its warm end chasing a target the room
already has.
_Avoid_: thresholds, settings, setpoints

**Price tier**:
Two thresholds off a 3 h moving average of the prices. The *deep* tier is the
80th percentile and allows -2 to -4 steps; the *mild* tier is the 40th percentile
and allows no deflection at all, only the comfort and target rules that apply
across a ramp. Together they make the coast graded: held across a ramp, deep
through a peak.
_Avoid_: bucket, band, category

**Preheat allowance**:
The extra 1.0 K above the owner's ceiling that the planner may use when a price peak
is within its lookahead, buying thermal storage while electricity is cheap.
_Avoid_: overshoot, boost

**Hold**:
A decision not to write this interval, always with a reason. Holding is normal
and expected; it is not an error state. Two of the reasons are about whether the
move is worth making at all: `one_step` (the deflection would be one the house
cannot feel) and `immaterial` (the plan does not beat staying put by a krona).
_Avoid_: skip, no-op, pause

**Hold cost**:
What the horizon costs with the knob left where it is, priced by the same
machinery as every candidate plan. ``hold_cost - cost`` is the plan's own claim
about what the write is worth, in SEK, and it is what the dwell gate compares
against.
_Avoid_: baseline, reference cost

**Dwell**:
The hour after a write in which a further write has to clear the hold cost by a
krona. It exists because the measured six days had 24 of 52 writes within ninety
minutes of the previous one and five in one 75-minute stretch alternating between
two offsets. Releasing a setback is exempt.
_Avoid_: cooldown, throttle, debounce

**Write fee**:
1.0 SEK charged by the planner for changing the offset, whatever the distance: a
write is one absolute encoder placement, so a six-step jump and a one-step nudge
cost the machine the same. Repeating the offset already on the knob is free.
_Avoid_: move penalty, step cost

**Flow lag**:
How long the heat takes to follow the knob: the offset moves the flow setpoint the
machine aims at, and its own controller walks there over tens of minutes. Modelled
as a first-order advance with `flow_lag_min` (45 min). The reason a coast has to be
commanded before the price rises (`docs/adr/0020`).
_Avoid_: dead time, delay, ramp

**Coast lead**:
How far ahead of an expensive stretch the coast starts, `coast_lead_min` (90 min).
The mask is extended backwards only: entering early spends heat that was going to
be spent anyway, while returning early would buy expensive heat for nothing.
_Avoid_: preheat, head start

**Coast trail**:
How far past an expensive stretch the coast would run if it were allowed to,
`coast_trail_min` (0 min, off). Measured as a loss on every rung — 24.72 → 20.69
SEK/day of arbitrage from 0 to 180 min, for 0.6 K of floor and 0.6 K of swing — so the
expensive mask is not extended forwards (`docs/adr/0021`).
_Avoid_: hold, extension

**Start fee**:
0.5 SEK charged on top of a write when the offset reverses direction. Every coast
is a round trip, and coming back up is what asks the compressor to start again. It
is a preference for fewer, deeper round trips, not a model of the compressor: the
pump starts 16-30 times a day on its own hysteresis while the controller writes
2-9 times (`docs/adr/0019`).
_Avoid_: compressor cost, cycle penalty

**Arbitrage**:
The achieved price advantage, in SEK/kWh: the day's plain mean price minus the
mean price the compressor actually ran at, weighted by its runtime. The one
number that distinguishes a controller buying cheap hours from one moving a knob
around; the six days to 2026-12-10 measured 0.00.
_Avoid_: saving, gain, profit

**Shadow**:
A mode in which the plan is computed and published but nothing is written. The
default after every restart.
_Avoid_: dry run, test mode, observe

**Act**:
The mode in which the plan's first offset is written to the knob.
_Avoid_: live, enabled, armed

**Advisory**:
A suggested VVM300 setting change or a data problem handed to the user in a
notification. Advisories are never written to the pump.
_Avoid_: request, command, recommendation

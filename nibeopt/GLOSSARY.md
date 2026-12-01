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
How far ahead the plan looks, 36 hours by default, truncated to whatever price
coverage exists. Beyond the horizon nothing is optimised.
_Avoid_: window, lookahead

**Predicted room temperature**:
The room temperature the plant model produces for a plan's offsets. It is a
model output, not a measurement, and every comfort decision is made on it.
_Avoid_: forecast, simulation, estimate

**Comfort band**:
The soft interval the predicted room temperature should stay inside, 20.5-22.5 C,
extended upward by the preheat allowance when expensive hours are due.
_Avoid_: setpoint range, tolerance

**Comfort floor**:
20.0 C, the hard bound. A plan that predicts going below it is not executed; the
controller falls back to the warmest reachable offset and says so.
_Avoid_: minimum, limit

**Preheat allowance**:
The extra 1.0 K above the comfort band that the planner may use when a price peak
is within its lookahead, buying thermal storage while electricity is cheap.
_Avoid_: overshoot, boost

**Hold**:
A decision not to write this interval, always with a reason. Holding is normal
and expected; it is not an error state.
_Avoid_: skip, no-op, pause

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

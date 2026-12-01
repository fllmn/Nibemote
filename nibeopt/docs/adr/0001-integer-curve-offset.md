# 0001 — The integer curve offset is the only control variable

Status: accepted (2026-12-01)

## Context

The VVM300 offers exactly one scalar actuator this project may use: the
front-panel *Förskjutning värmekurva* knob, which shifts the heating curve
vertically. Everything else — curve slope, DHW start/stop, flow limits,
gradminuter — is either safety-relevant or requires fragile display-key
navigation, and both are out of scope for a control loop.

The knob is not a continuous input. The panel reports an absolute encoder
reading 0-255, the VVM300 quantises that into whole curve-offset steps, and the
mapping is fixed and now measured on the machine (2026-12-01): base 128, 12.75
readings per step, one step worth 1.9 K of flow setpoint. The encoder's 0-255
spans the pump's whole -10..+10, so all 21 offsets are reachable — but only if
the base is 128. A base off the middle loses an end of the range.

The obvious alternative is to expose the offset as a float in K, because that is
what a general optimiser emits. The bridge this project replaces did exactly
that, and paid for it: the controller's output had to be quantised by a magic
constant before it could be actuated, the quantiser lived in an HA script rather
than in the controller, and the controller could therefore never reason about
its own resolution, its own reachable range, or the cost of a move.

## Decision

The controller's decision variable is the integer step. Floats in K never cross
the controller's boundary; K appears only inside the plant model, as the flow
setpoint consequence of a step.

Consequences that follow and are relied upon elsewhere:

- The planner's action set is the reachable step range, so it can never plan a
  move the actuator cannot make.
- The move penalty, the rate limit, and the "prefer fewer, larger moves"
  preference are all expressed in steps, which is the unit the hardware costs.
- The write path takes a step, not a K displace; the K path is kept only for
  anything that still speaks K.
- The reachable range is a consequence of the base, not a fixed limit: the
  calibration run measures base, and 128 is the value that makes the reachable
  range the pump's full -10..+10. A base chosen off the middle silently costs an
  end of the scale.
- Reachability is a round trip, not a range check: a placement is clamped to
  0-255 before it is sent, and the pump reads a clamped placement as the offset
  at that end, so "can this offset be expressed" means "does its placement read
  back as it".

## Alternatives rejected

- **Command K, quantise downstream.** Keeps the optimiser simple, but pushes the
  actuator model into a second place that does not know the plan, cannot price a
  move, and cannot refuse a plan that is infeasible by construction.
- **Command the encoder reading directly.** Finer than the VVM300 acts on, so it
  buys nothing and makes every logged command mean something different from what
  the pump does.
- **Model the compressor or flow setpoint instead.** The pump is on/off with its
  own gradminuter; there is no modulation to command and no flow feedback to
  observe. Out of scope by observation, not by preference.

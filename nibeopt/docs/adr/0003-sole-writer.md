# 0003 — nibeopt is the only writer of the curve offset

Status: accepted (2026-12-01); heatpump_optimizer removal is planned, not done

## Context

Home Assistant currently runs `heatpump_optimizer`, which publishes a curve
displace for an ECL110 to MQTT topic `nibemote/curve_displace`. An automation
consumes that topic and calls the curve script, which quantises K into steps,
writes the knob and waits for the echo. That is one writer with its own
quantiser, its own units, and no knowledge of the knob's reachable range.

Adding nibeopt next to it would mean two writers with two different ideas of
what the offset means, on an actuator that has no readback: the ESPHome knob
number is an optimistic echo of whatever was last written, so a second writer is
invisible to the first until the house is already warm or cold.

## Decision

nibeopt owns the curve offset. It is the only thing in Home Assistant that writes
it, and the write always goes through the guarded script, never straight at the
knob number.

Sequencing, so the transition never leaves two live writers:

1. **Now.** heatpump_optimizer keeps running, its MQTT arm is switched off, and
   its plan is available for comparison while nibeopt is in `shadow`.
2. **When nibeopt is trustworthy.** The automation
   `nibemote_curve_displace_from_optimizer` is deleted together with the
   heatpump_optimizer integration. Nothing of nibeopt depends on either.
3. **Always.** nibeopt detects a foreign write — the knob's echo no longer
   matching what nibeopt last wrote — and demotes itself to `shadow` with a
   notification rather than re-asserting. That rule exists precisely because a
   reader with no readback cannot distinguish its own write from someone else's.

The controller also refuses to act on a display that is not on a main screen,
because the knob edits the value of a setting screen. That guard lives in the
script, and nibeopt pre-empts it rather than discovering it by refusal.

## Alternatives rejected

- **nibeopt as arbiter over heatpump_optimizer's plan.** Keeps a planner whose
  output is an ECL110-oriented float in K, which cannot express move cost,
  reachable range, or the pump's actual resolution. It also keeps a dependency
  the owner intends to delete.
- **Priority mutex between two writers.** The arbitration state would itself need
  readback to be meaningful, and there is none.
- **Writing the knob number directly.** Loses the script's guards: emulation
  armed, display polled, main screen, placement range, echo wait, failure
  notification. All of those are safety behaviour on a heating system.

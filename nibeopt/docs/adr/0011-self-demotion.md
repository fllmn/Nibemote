# 0011 — HA was never rebooting; the controller was demoting itself

Status: accepted (2026-12-02).

## Context

The owner reported having to set the mode to `act` twice in one day, and asked whether
Home Assistant was rebooting unexpectedly. It is not. Two separate faults made that
read like a restart.

**First, the evidence that HA stayed up.** `sensor.nibe_vvm300_display_row_4` is
written by the panel poll every minute or two, so it is a heartbeat for the host and
the recorder together. From Tue 23:23 to Wed 15:57 it has **no gap longer than eight
minutes**. Whatever was wrong, HA was alive and recording throughout. The gaps that did
appear were in `pyscript.nibeopt_plan` — the app's own ticks — and they line up with the
stale-context episode in [0010](0010-stale-context.md), not with the host.

**Second, the two demotions.** `input_select.nibeopt_mode` went to `shadow` at 03:15:07
and 13:15:08, and each had a notice beside it:

```
03:15:07  knob reads 128, expected 115: something else wrote it
13:15:08  knob reads 115, expected 128: something else wrote it
```

`pyscript.nibeopt_written_at` shows the app itself writing at 03:15:04 and 13:15:04 —
three seconds before each demotion. So the controller wrote the knob, a second tick ran
almost immediately (the price `state_trigger` fires whenever the Nordpool sensor
updates), the panel had not yet applied the new placement, and the echo still read the
old offset. That is exactly what the 90 s grace window exists for, except:

```python
raw = _state("pyscript.nibeopt_written_at")
return now - float(raw)          # ValueError -> 1.0e9
```

`_state` reads through pyscript's state cache, which can still hold the value from
*before* the `state.set` — the same trap that beat the instance guard in 0010. It
returned `"none"`, `float` raised, and the fallback is "effectively forever", so the
grace window was considered long expired and a three-second-old echo mismatch was
called a foreign write. The controller demoted itself, in `act` mode, because of its own
knob movement. From the outside that looks like "the mode keeps resetting".

**Third, the thing that made those races frequent.** Between 16:00 and 19:15 the plan
alternated between `0` and `-1` *every quarter hour*, so the knob was written twice an
hour. `_simulate` charged `move_penalty` for every change in a schedule but started with
`previous = None`, so the move from where the knob actually was cost nothing. A price
wobble worth a hundredth of a krona was therefore enough to flip the first offset, and
the plan had no hysteresis at all.

## Decision

- **`core.write_age_s(now, remembered, persisted)`**: the app keeps its own last write
  time in memory and that wins; the persisted entity is the fallback for across a
  restart. Memory cannot go stale through a cache. Unknown on both returns "forever",
  because an unknown write time must not silence the foreign-write check.
- **The first move is charged.** `_simulate` starts at `current_step`, so leaving the
  knob where it is costs `move_penalty` like any other move. That is both more honest —
  the plan's cost now includes what it is about to do — and the hysteresis the schedule
  needs: a marginal edge no longer moves anything.
- **`CORE_REV`** joins the fingerprint. Two behaviour changes in one day moved no
  default, so the published fingerprint would have called an old context current.

Verified on a sliding-horizon fixture (the real controller replans every quarter hour
against a horizon that has moved one interval): for a single 15-minute price bump the
old cost model went `0, 0, -1, -1, -1, -1, -1, -1, -2, 0` — two steps down, then a jump
back — and now goes `0, 0, -1, -1, -1, -1, -1, -1, -1, 0`. The regression test fails on
the old behaviour and passes on the new, which was checked by running it against a copy
of the module with `previous = None` restored.

## Consequences

- The mode should now stay where the owner puts it. If it drops to `shadow`, the notice
  beside it means what it says: something other than the controller moved the knob.
- The knob is no longer written twice an hour for nothing. A step change costs 0.25 SEK
  whether it is the first or the fifth, so the plan only moves when the price structure
  pays for it — which is also why predicted costs rose by roughly one move.
- Two failures in two days both came from trusting a pyscript state read immediately
  after a state write. The rule to carry forward: **state is for the future, memory is
  for now**, and any window that matters must be measured against the process's own
  clock.
- `pyscript.nibeopt_stale` and `core_fingerprint` are the two things to look at when the
  dashboard and the pump disagree. Neither existed yesterday, and either would have
  shortened both of these episodes.

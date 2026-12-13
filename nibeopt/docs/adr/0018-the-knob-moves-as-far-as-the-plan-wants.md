# 0018 — The knob moves as far as the plan wants, in one write

Status: accepted (2026-12-13). Amends the candidate search in
[0004](0004-candidate-search-instead-of-dp.md); supersedes the move limit that came with
it.

## Context

`PlanConfig.max_move_steps = 2` clipped the **first** interval of every candidate
schedule to within two steps of the offset the knob was on, so the plan could only ever
walk toward its own answer, two steps per quarter hour.

That was a defence against a large single jump, and it was in the wrong place. What it
actually did was make the plan's answer unreachable:

- **A coast starts when its block starts.** The plan commands one interval — the one
  happening now. If the expensive block begins at 13:15 and the shape asks for
  `hold − 6`, the tick at 13:15 could only command `hold − 4`. The next two ticks
  walked −6 and −8, so the first half hour of the block was spent at the wrong offset,
  and the deepest rung arrived at 13:45. On a 2 h block that is a quarter of the coast
  wasted.
- **Each rung of the ladder is a write.** Three writes instead of one, three
  `script.vvm300_set_heat_curve_displace` calls on the pump, three entries in the
  offset history, three chances to trip the echo guard.
- **It fought the dwell gate.** `decide` already refuses a new coast inside
  `min_dwell_s` (60 min) unless it beats simply staying by `min_move_gain_sek`, and
  `move_penalty` already charges the *search* 0.25 SEK per step change. Walking the
  knob had no such justification: it was not a policy about movement being expensive,
  it was a limit on how fast a message could be delivered.
- Where the knob is also changed the plan's own reasoning: the same prices and the same
  room produced a different first step depending on the current offset, because the
  window, not the shape, set the answer.

Measured against the live series: at 13:15 today's prices gave a shape whose first
interval was `hold − 6`; the controller could not express it.

## Decision

**The first interval of a shape is the shape's own offset.** `_schedules` clamps to what
the knob can physically reach (`actuator.clamp`) and to nothing else; `max_move_steps`
is deleted from `PlanConfig` and from the app's config.

What bounds movement now, and why that is enough:

- only one interval is ever written per tick, and the plan is recomputed every 15
  minutes — a jump is a decision, not a ramp;
- `decide` still refuses a new coast inside the dwell window without a material gain,
  and still allows any return toward the hold (that is the correction, not a bet);
- `move_penalty` prices movement inside the search, so a shape that changes offset pays
  for it;
- the offset is a curve displacement in whole steps on a panel menu, the same knob the
  owner turns by hand to any value: there is no mechanism to shock.

`origin_step` stays, for a different reason than before. It is no longer the base of a
reach window; it is how the controller recognises that the plan wants the offset the
knob already holds and answers `reason: unchanged` instead of writing it again --
including on a fresh install, where the panel's echo is the only signal available.

If chattering ever shows up — the offset moving on consecutive ticks because the shape
it likes keeps changing — the fix belongs in the dwell and gain gates, which act on
*value*, not in a step counter that acts on *distance*. `CORE_REV` moved to
`2026-12-13a` and the fingerprint is otherwise unchanged: the shape menu is the same,
only its first interval is now honest.

# 0012 — A coast may run to the edge of the horizon, and one reading is not evidence

Status: accepted (2026-12-03). Amends [0010](0010-stale-context.md) and
[0011](0011-self-demotion.md).

## Context

Two more faults surfaced on the third day of `act`, both of them mine.

**The tail guard was scoped wrong.** [0011](0011-self-demotion.md) required the offset
a plan leaves the knob on to settle at or above the floor, to stop a permanent setback.
On 2026-12-03 the horizon ended *inside* a 7 SEK morning, so the best plan ended on a
−4 coast — correct behaviour — and the guard read that as "leaves the knob somewhere the
house cannot live". Measured on the live series: the deep plan cost **102.21** and the
flat one-step plan **113.97**, and the flat one won by 12 SEK. Coasting when electricity
is expensive is the entire job; the plan was penalised for doing it at the horizon's
edge.

**A single disagreeing echo demoted the controller.** After [0011](0011-self-demotion.md)
gave the app an in-memory write clock, it still demoted itself at 17:30:08 — three
seconds after its own successful write at 17:30:05. The clock only helps the context that
*did* the write. A sibling context, evaluating in the same second, reads
`pyscript.nibeopt_written_at` through pyscript's cache, gets the pre-write value, sees a
disagreeing echo and calls it a foreign write. Two contexts of the same code can coexist
after a reload, so this is not a theoretical race.

## Decision

- **The tail guard applies only when the horizon ends outside a coast.** If the last
  interval is expensive or mild, the plan is *supposed* to be coasting then; the mask is
  what ends a coast and the next tick replans. Measured effect: 113.97 to 102.21 on the
  live series, and on a rise-to-the-end fixture 63.52 to 52.81.
- **`core.echo_disagrees()`** holds the comparison, and **`PolicyConfig.override_strikes
  = 2`** requires the echo to disagree on two consecutive ticks before demoting. The
  strike count lives in the app and resets the moment the echo agrees. A real foreign
  write persists, so it is caught one tick later; a panel that is still applying our
  write is not.
- **The grace window stays** (90 s, now measured from the in-memory clock where one
  exists) as the first line of defence. The strike rule is the second, and it is the one
  that does not depend on clocks or caches at all.

## Consequences

- The plan now takes the deep coast through a 6–7 SEK morning instead of holding one
  step, which is the behaviour the owner asked for on 2026-12-01 and again today.
- Demotion is now a two-sample decision, so the owner's `act` setting is no longer
  cleared by the controller's own write. A foreign write is still caught, one tick later
  than before — an acceptable trade for a heating controller whose normal operation is a
  write every few hours, not every tick.
- Both faults were found by reading the recorder rather than the code: prices against
  the chosen offsets showed a 12 SEK gap, and `written_at` against the demotion timestamp
  showed three seconds. The dashboard shows neither, which is why it is worth charting
  the prediction against the offsets.
- The lesson from [0011](0011-self-demotion.md) generalises: any window measured against
  "when we last acted" must be robust to *another copy of us* evaluating at the same
  time, not only to a stale cache. Counting consecutive disagreeing observations is the
  cheapest way to be.

# 0007 — A target to hold, a floor to coast to, and a refitted envelope

Status: accepted (2026-12-01). Amends [0006](0006-band-is-a-filter-not-a-price.md).

## Context

0006 made the band a filter tier so a cheap plan could not sit below 20.5 C. That
was right, and it produced a new failure the first time the plan went to `act`: on a
day with a 1.8x price spread the only affordable coast was one step, and asking for
two was rejected.

Three things were wrong, and they compounded.

**The band's interior was free.** With no cost inside the band, the cheapest plan is
always the coldest allowed one. Lowering the band to let a deeper coast through did
not produce a deeper coast — it produced a *permanent setback*: band 20.0 gave "run
one step colder all day, 45.97 SEK, room drifts to 20.15 C". Tomorrow would go
another step colder. Nothing in the model says the house should come back.

**The coast range was the band's, not the floor's.** A coast is supposed to dip
below where the house normally lives; judging it by the band made every useful coast
look like a comfort breach.

**The envelope was fitted cold.** With the knob on offset 0 and 4.6-5.5 C outdoor,
the living room measurably sat at 21.6-21.9 C. `envelope_kw_per_k = 0.25` predicts
21.0 C there. Every coast therefore looked like it took on a heat debt that could
never be repaid inside the 24 h horizon, so the search avoided them.

## Decision

- **`envelope_kw_per_k` 0.25 to 0.23**, from the steady state above: 0.23 predicts
  21.59 C and matches the machine. One step is worth about 1.1 K of steady-state
  room temperature here, not the 2.5 K the code claimed.
- **A target to hold**: `target_c = 21.5` with `weight_target = 1.0` SEK per kelvin
  per hour below it, charged only outside an expensive stretch. This is what turns
  "as cold as allowed" into a cost and stops the daily ratchet. At 1.0 a permanent
  one-step setback is priced at 29.48 SEK against a 7.8 SEK energy gain, so it loses.
- **The coast may reach the floor**: during an expensive stretch the permitted lower
  limit is `floor` (now 19.5 C, at the owner's request) instead of the band's 20.5 C.
  Outside a stretch the band still governs. The band tier is judged on the
  non-expensive intervals, so coasting does not demote a good plan.

Measured on the live day, with the target and the new floor:

| schedule | energy | comfort | move | total | min room |
| --- | --- | --- | --- | --- | --- |
| constant 0 | 52.31 | 0 | 0 | 52.31 | 21.63 |
| constant -1 (the ratchet) | 44.47 | 0 | 29.48 | 73.94 | 20.65 |
| one step in the block | 49.85 | 0 | 0.50 | 50.87 | 21.23 |
| **two steps in the block** | 47.64 | 0 | 1.00 | **49.92** | 20.84 |
| three steps in the block | 45.68 | 0.07 | 1.50 | 48.25 | 20.46 |

The plan now coasts two steps through the evening block: 48.97 SEK against 52.31 for
sitting on the curve, room down to 20.84 C and back.

## Consequences

- `weight_target` is the honest comfort dial: 1.0 SEK/K/h means a kelvin is worth
  about 1.0 SEK per hour to hold. Raising it holds the target tighter and coasts
  less; lowering it coasts deeper. It is one number to argue about instead of three
  band constants.
- The floor is now a real operating limit, not a formality. At 19.5 C the planner may
  take the room there during an expensive stretch; the model's room trace should be
  watched against the sensor for the first week of `act`.
- The model is still hand-set. The envelope fit rests on one evening at offset 0 in
  mild weather; a cold snap will show whether it holds.

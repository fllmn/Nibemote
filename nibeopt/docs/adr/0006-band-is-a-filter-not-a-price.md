# 0006 — The plan may not leave the comfort band to save money

Status: accepted (2026-12-01).

## Context

The planner produced a flat plan — every interval on offset 0 — for a day whose
price ran 1.68 to 3.06 SEK/kWh with one expensive evening block. Two separate
faults made that look like a broken optimiser.

**The candidate ladder had no mild coast.** Coast offsets were `-4, -6, -8, -10`.
One step is 1.9 K of flow, and the house holds the band for hours, so every one of
those walks the room through the band and is rejected or heavily penalised. There
was nothing between "sit on the curve" and "coast hard", so the cheapest *feasible*
shape was always the curve. Measured on the real series: a coast of -1 during the
evening block costs 51.7 SEK in energy against 54.1 for the curve — the search
could not express it.

**The band edge was only a price.** `Comfort.weight_band` at 5 SEK per kelvin-hour
is cheaper than an evening of energy, so a candidate that dipped 0.2 K below the
band for six hours still won. That is the wrong reading of a comfort band: 20.5 is
where the house is meant to live, not a tariff.

Two smaller things mattered: `move_penalty` at 0.5 SEK per step change was above
what a step is worth over a block (about 0.35 SEK/h), so it vetoed the very moves
it was meant to ration; and the expensive mask toggled across short cheap gaps,
paying two changes per spike.

## Decision

- **Two tiers of feasibility.** A candidate that holds the whole band always beats
  one that only holds the floor, whatever the price. The floor stays the hard
  filter, and the priced band penalty stays as the fallback ordering when nothing
  holds the band. `notes` says which tier was used.
- **The coast ladder includes the mild steps**: `-1, -2, -3, -4, -6, -8, -10`, and
  the constant ladder gains `-1` and `+1`. 38 candidates instead of 24: 4.6 s per
  tick under pyscript instead of 3.2 s, still once per quarter hour.
- **`move_penalty` 0.25 SEK per step.** A step is worth roughly 0.35 SEK/h of
  electricity across an expensive block, so a penalty of 0.5 could never be paid
  back.
- **Short cheap gaps are merged** (`merge_gap_intervals = 4`, one hour) so a spike
  with a quiet half hour inside it produces one block and two moves, not a flap.

Effect on the live day: 54.08 SEK flat, 51.99 SEK with a single -1 coast through
the evening block, minimum room 20.71 C, first offset unchanged so nothing is
written until the block approaches.

## Alternatives rejected

- **Raise `weight_band` until the plan stays in band.** It works, but it makes
  comfort a price again and leaves the same failure available at a higher number.
  A tier states the intent directly and cannot be outbid.
- **Hard-reject anything below the band, like the floor.** Too brittle in a cold
  snap: the only way to keep the house warm may be to sit below the band, and
  refusing to plan at all is worse than planning on the floor tier. The tier
  ordering keeps that escape while making it a last resort.
- **Grow the search (more offsets, more leads).** Every candidate costs a full
  96-interval simulation under an interpreter; 38 is already 4.6 s per tick. The
  mild steps were the missing dimension; more of the same buys little.

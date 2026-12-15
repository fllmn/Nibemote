# 0021 — The coast ends where the price block ends, not later

Status: accepted (2026-12-15). Amends [0020](0020-the-knob-is-a-target.md).

## Context

[0020](0020-the-knob-is-a-target.md) moved the coast's leading edge backwards by
`coast_lead_min`, because entering early spends heat that was going to be spent anyway.
The trailing edge was left where it was: the coast stops on the last expensive interval.

The 2026-12-14 window says that is not what the pump does. The block's dearest intervals
ended at 18:00 and the plan returned from `-9` toward the curve at 17:58, yet the
compressor went on running for **1.67 h at 5.0 SEK/kWh or more**, burning roughly 3 kWh
in the hour and a half after the price had already come down. If the pump keeps running
past the block, then the coast should keep going too — that was the hypothesis to test.

## Decision

**The trailing edge stays at rest.** `PlanConfig.coast_trail_min` now exists, extends the
expensive mask *forwards* in `coast_mask_for` exactly as `coast_lead_min` extends it
backwards, defaults to `0.0`, and is carried in the core fingerprint (`trail0.0`) so a
plan can say which edge it was planned with. The measured answer is that a trail buys
comfort, not arbitrage, and the owner's box already grants the comfort.

## Evidence

Closed loop, live 48 h prices tiled, 4 days, 15-min steps, the real `decide` and policy
gates, lead 90 min, judged against a plant that carries the 45-minute flow lag, owner's box
(19 °C target, 15.5–20.5 °C / 17.25 floor of the band):

| trail | SEK/day | hold SEK/day | arbitrage SEK/day | writes/day | reversals/day | min room | swing |
| --- | --- | --- | --- | --- | --- | --- | --- |
| **0 min** | **99.15** | 123.86 | **24.72** | 2.00 | 1.25 | 16.52 | 2.43 |
| 45 min | 99.86 | 123.48 | 23.62 | 3.00 | 1.25 | 16.75 | 2.20 |
| 90 min | 100.32 | 123.21 | 22.88 | 3.00 | 1.25 | 16.87 | 2.07 |
| 120 min | 101.01 | 122.86 | 21.85 | 3.25 | 1.25 | 17.07 | 1.88 |
| 180 min | 101.84 | 122.53 | 20.69 | 2.25 | 0.75 | 17.11 | 1.84 |

Every rung of the trail costs money: the arbitrage falls monotonically, 24.72 → 20.69
SEK/day, about 4 SEK/day at three hours, and it also costs a write a day at 45–120 min. What
it buys is on the other side of the table: the floor rises 0.6 K and the swing shrinks by
0.6 K, which is a comforter, not a controller. Spending 4 SEK/day for warmth the box already
allows is not a trade the plan should make on its own.

The reason is the shape of the day, not the machine: the intervals after a peak are already
on their way down and the house is already below target, so every extra quarter hour at the
low offset has to be repaid in the next hour at prices at least as high as the ones it
skipped. The lead works because it is *ahead* of the dearest intervals, where the heat it
spends is the cheapest of the day; a trail sits *behind* them, where it is not.

And the observed 1.67 h of expensive runtime is not a mask problem at all. The return is a
single write; what keeps the compressor going afterwards is the machine's own integrator,
its minimum runtime and the flow setpoint walking down over tens of minutes. That is the
`flow_lag_min` already modelled, and the lever for it is the lead (bring the house down
*before* the block), not the trail.

## What would change the answer

If the machine ever shows a coast that *holds* through a falling price and still pays for
itself — more runtime at low prices after a block than before it — the trail becomes a real
knob. The rolling arbitrage entity (`pyscript.nibeopt_arbitrage_24h`) is the instrument for
that: it prices the last 24 h of runtime against the last 24 h of clock every quarter hour,
so a trail that helped would show up as a higher achieved arbitrage within a day of being
switched on. Until then the default stays `0.0` and the knob is a measurement, not a policy.

# 0020 — The knob is a target, so the coast starts before the price does

Status: accepted (2026-12-13). Amends [0018](0018-the-knob-moves-as-far-as-the-plan-wants.md)
and [0019](0019-a-write-costs-a-start-costs-more.md).

## Context

The planner applied a commanded offset's flow to the plant **in the same interval it
commanded it**. The owner's objection is exactly right: that is not what the machine does.
The knob sets the *curve displacement*, and the flow setpoint the VVM300 aims at moves with
it — but the heat that arrives follows over tens of minutes, because the compressor's own
controller is an integrator (gradminuter) with a minimum runtime and hysteresis. Lowering
the offset at 13:15, when the price rises, buys the expensive interval at hold prices: the
saving shows up an hour later.

The same mistake was in the shapes. Every coast began on the first *expensive* interval,
because that is where the mask said the coast was allowed. Even a planner that knew about
the delay could not express "be at the low offset before the block opens".

## Decision

**The applied flow lags the commanded offset.** `PlanConfig.flow_lag_min` (45 min) is a
first-order advance toward the commanded shift, per interval, on top of the room's own
1R1C time constant:

```
shift(k) = shift(k-1) + (commanded_shift - shift(k-1)) * (interval / lag)
```

That is a setpoint *walk*, not a dead time: the controller starts moving at once and takes
tens of minutes to arrive. The room integrator behind it then delays the heat further,
which it always did. With no lag the model says a coast saves its full value from its first
interval; that was the optimistic half of every plan.

**Coasts start `coast_lead_min` before the price does.** The expensive mask is extended
backwards by the lead (`coast_mask_for`), on the leading edge only: coming back early would
buy expensive heat for nothing, whereas *entering* early spends cheap heat that was going
to be spent anyway. So the shape is: coast from one lead before the block, through the
block, return at its end.

## Evidence

Closed loop, live 48 h prices tiled, 15-min steps, the real policy gates, judged against a
plant that *does* have the 45-minute lag (only that makes the comparison honest), owner's
box (19 °C target, 15.5–20.5 °C), 4 days:

| planner | SEK/day | writes/day | starts/day | min room | swing |
| --- | --- | --- | --- | --- | --- |
| no lag, no lead (and a plant with no lag) | 21.23 | 3.2 | 2.2 | 16.76 | 2.16 |
| no lag, no lead (plant has the lag) | 22.19 | 3.0 | 2.2 | 16.79 | 2.13 |
| lag, **no lead** | **19.40** | 2.8 | 2.2 | 17.16 | 1.77 |
| lag + lead 45 min | 21.21 | 2.5 | 1.2 | 16.83 | 2.12 |
| lag + lead 90 min | 22.68 | 2.5 | 1.2 | 16.64 | 2.30 |
| lag + lead 120 min | 23.92 | 2.5 | 1.2 | 16.57 | 2.37 |

The middle row is the trap the owner identified in advance: a planner that learns about the
delay but keeps coasting *at* the block becomes timid, and loses 2.8 SEK/day. The lead is
what converts the knowledge into behaviour — it recovers the naive result and halves the
number of direction reversals, 2.2 → 1.2 per day, which is the start count this controller
is responsible for.

90 minutes is the default: 120 measured 5 % better on this window, but it asks the house to
start cooling two hours before a peak that only exists in a forecast, and one 48 h window
is not enough to spend that.

## What is still not modelled

The lag is a single time constant for a machine whose response depends on outdoor
temperature, compressor stage and how much deficit its integrator has accumulated. It is
fitted to nothing yet — 45 minutes is the order of the flow-setpoint walk implied by the
2026-12-04 and 2026-12-13 stretches, not a measurement of the setpoint itself. The panel
can be read for the flow setpoint (the display rows carry it), so the honest next step is to
record write-to-setpoint-move for a week and fit the constant, the same way the plant was
fitted in 2026-12-01.

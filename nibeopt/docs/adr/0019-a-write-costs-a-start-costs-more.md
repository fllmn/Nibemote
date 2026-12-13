# 0019 — A write costs, a step does not, and a start costs more

Status: accepted (2026-12-13). Amends [0018](0018-the-knob-moves-as-far-as-the-plan-wants.md);
supersedes the per-step movement charge that came with
[0011](0011-self-demotion.md).

## Context

The planner charged `move_penalty` **per step of offset change**: `0.25 × |step −
previous|`. That number was doing three jobs, and it was wrong about the first one.

**The write is one absolute placement.** `script.vvm300_set_heat_curve_displace` sends a
single encoder value to `number.nibe_vvm300_display_knob`; it does not press the menu once
per step. A six-step jump and a one-step nudge are the same panel interaction, so a charge
that scales with distance was pricing a mechanism the machine does not have. Measured in a
closed-loop sweep over the live 48 h price series (a 24 h plan from every 45 min, 15-min
steps, the real `decide`, the real plant): per-step against per-write was worth **0.2
SEK/day**, i.e. nothing, with identical comfort.

**And the knob is not the compressor.** The owner's objection was exact: the offset is a
flow-temperature *level*, and what costs money and wear is compressor starts. Counted off
the pump itself for six days (`binary_sensor.nibe_vvm300_compressor_running`, cross-checked
against the cumulative `compressor_starts_candidate` register, +132 over 5.2 days):

| day | compressor starts | our offset writes | offset range |
| --- | --- | --- | --- |
| 12-08 | 30 | 7 | −1 … 0 |
| 12-09 | 22 | 9 | −4 … 0 |
| 12-10 | 23 | 4 | −1 … 0 |
| 12-11 | 21 | 9 | −4 … 0 |
| 12-12 | 16 | 9 | −7 … +10 |
| 12-13 | 20 | 2 | −5 … −3 |

The machine starts 16–30 times a day on its own hysteresis (20–50 min blocks) while the
controller writes 2–9 times, and the correlation between the two series is **−0.10**. So
the planner cannot set the start count; what it sets is the flow level those starts are
spent at, and how many round trips of its own it adds on top.

## Decision

**`move_penalty` is per write, at 1.0 SEK.** A change of offset costs the same whatever
the distance; repeating the offset already on the knob costs nothing. One krona is roughly
the value of forty minutes of compressor time at these prices, which is the same order as
`min_move_gain_sek` and keeps the charge meaningful without making it a lock.

**`start_penalty` is new, at 0.5 SEK, charged on a direction reversal.** Every coast is a
round trip — down into the expensive block, back up after it — and coming back up is what
asks the compressor to start again. This is a charge on the *shape of the policy*, not a
model of the compressor, and it is deliberately small: at 2.0 SEK per reversal it vetoes
coasting altogether. Measured effect at 0.5–1.0 SEK: worth 1.4 SEK/day of arbitrage traded
for a warmer floor (minimum room 15.94 → 16.16 °C, kelvin-hours under 16.5 °C from 0.93 to
0.39), which is the honest description — it buys comfort, not money.

**The descent budget goes to 3.0 K**, where the depth menu stops binding. The 2026-12
probe held `hold − 4` for three hours and spent 0.55 K of a 2 K budget, and the closed loop
shows 2 K, 3 K, 4 K and 5 K are identical in plan until the budget passes 2 K; 3 K is
0.22 SEK/day better with the same comfort. Raising it is not the lever it was argued to be
— see the sweep in the README.

**The comfort box widens, and honesty about the trade.** `weight_target` goes 1.0 → 0.5 SEK
per kelvin-hour: with the target charge that high the planner will not spend kelvins even
when the price spread clearly pays for them. Closed-loop, that single change plus the fees
above moves the captured arbitrage from 11.2 to 15.3 SEK/day (of a 108 SEK/day bill) with
the minimum room at 16.42 °C and a 1.6 K swing — and the same sweep says the *large*
gains come from the owner's own box: 15.5–20.5 °C is +36 %, 14–21 °C is +139 % but at a
14.9 °C minimum and a 3.1 K swing.

## What this is not

It is not a compressor model. Neither the plant nor the policy can see `gradminuter`,
hysteresis or the pump's own start criterion; the start fee is a preference for fewer,
deeper round trips. If the start count is to be reduced for real, the lever is on the
machine (or in the nibemote2 firmware that can write those settings), not in `nibeopt`.
The measurement that would settle it — starts per day against offset level and outdoor
temperature — needs the start counter logged alongside `pyscript.nibeopt_curve_offset`
for a few weeks.

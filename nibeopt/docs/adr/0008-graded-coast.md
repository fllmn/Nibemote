# 0008 — A graded coast, off smoothed prices

Status: accepted (2026-12-01). Amends [0006](0006-band-is-a-filter-not-a-price.md)
and [0007](0007-target-and-floor.md).

## Context

0007 fixed *whether* a coast is allowed: the band governs normal operation, the floor
governs a coast, and a target prices the kilometres in between. It did not fix *how
much* coast. On the first live day in `act` the owner read the chart and said two
things that turned out to be one problem:

- the plan is flat while the prices are not, and it needs a deflection of −2 or more
  to have any effect on the house;
- the expectation is a coast from 07:00, when the price steps up, and a deeper one
  after 15:00, when the peak arrives.

The plan was flat from 21:15 to 16:00. Two causes:

**One cliff, at p80.** The deep threshold on that day is 2.744 SEK on the *smoothed*
series, and the smoothed price only crosses it at 16:00. The morning step to
2.30–2.47 — a 25 % rise that lasts seven hours — sat under the cliff and got no
response at all. A second, shallower tier is what answers a ramp.

**One depth for the whole block.** `expensive_steps` gave the search −1, −2 and −3, but
every expensive interval got the same one. So the search could only choose between
"nothing" and "coast as deep as the peak allows for the entire block", and with the
target priced in, "nothing" often won.

The raw threshold also flapped: at 15-minute resolution a ±0.03 SEK wobble around the
threshold moves intervals in and out of the mask, and the knob follows. The moving
average over `smooth_intervals = 12` (3 h) is what makes the mask describe a trend
rather than the wobble, and the 4-interval gap merge keeps one short cheap dip from
splitting a block in two.

## Decision

- **Two tiers, both off the smoothed series.** Deep: p80, steps −1 to −3. Mild: p40,
  step −1. The graded candidate shape runs deep where the deep mask holds, mild where
  the mild mask holds, and holds the curve elsewhere. Both tiers are still filters:
  the band is judged on the intervals that are not coasting (`min_room_normal`), so a
  good coast is not demoted for dipping.
- **`moderate_quantile = 40`**, calibrated on the live day rather than chosen:

  | quantile | first coast | total SEK | min room | min room normal |
  | --- | --- | --- | --- | --- |
  | 40 | **07:00** | **43.84** | 20.09 | 21.70 |
  | 50 | 08:45 | 44.38 | 20.15 | 21.69 |
  | 55 | 08:45 | 45.47 | 20.22 | 21.45 |
  | 60 | 09:00 | 45.58 | 20.24 | 21.49 |

  p60 also toggled back to the curve across the cheap 11:00–12:45 dip and out again,
  paying two move penalties and putting a notch in the chart. p40 holds one continuous
  coast across it and is a full 1.7 SEK cheaper. It starts the coast in the hour the
  price actually steps up, which is the behaviour the owner predicted from the prices
  alone.

Measured on the live series, totals including the target charge and the move penalty:

| schedule | total SEK | min room | min room normal |
| --- | --- | --- | --- |
| hold the curve (offset 0 all day) | 52.34 | 21.63 | 21.70 |
| one step colder all day | 46.12 | 20.65 | 21.05 |
| **graded: −1 from 07:00, −3 from 16:00, −1 from 20:45** | **43.84** | 20.09 | 21.70 |

## Amendment, 2026-12-10: the mild tier stops deflecting

The mild tier above was calibrated on the model, which said one step holds the band
while saving energy. Six days of `act` (2026-12-05 to 2026-12-10, 139 compressor hours)
measured the pump instead:

| offset | hours held | compressor duty cycle |
| --- | --- | --- |
| 0 | 69.7 | 52 % |
| −1 | 47.7 | **52 %** |
| −2 | 8.0 | 39 % |
| −3 | 7.5 | 34 % |
| −4 | 4.8 | 42 % |

One step is not a coast the house can feel: it held 47.7 hours and moved the duty cycle
by nothing at all. The other 117 of 138 hours were spent on 0 or −1, i.e. the standing
tilt was most of what the controller ever did, and it was the part that did nothing.

So `moderate_steps` is `(0,)`: the mild tier still exists as a *mask* — the band applies
and the target is charged across the ramp, so a plan cannot leave the room cool there
for free — but nothing is deflected into it. `expensive_steps` starts at −2 for the same
reason. The graded candidate class and its shape are unchanged.

## Consequences

- The plan now has a shape on the chart: 0 tonight, −1 through the day, −3 across the
  evening peak, back to −1 after it. The house follows roughly 1.1 K per step, so the
  room glides down through the day instead of stepping once.
- The graded plan beats a permanent one-step setback by 2.3 SEK *and* leaves the
  non-coasting intervals at 21.70 °C, inside the band. The ratchet that 0007 fixed has
  not come back through the mild tier.
- Depth is now an expression of price level, not a single knob. `expensive_steps` and
  `moderate_steps` are what to change when the house turns out to want more or less
  deflection, and the plan's headline number tells you what it is worth.
- ~~The mild tier is where a ratchet would hide if the target were ever removed: it
  costs only 0.9 SEK more than a permanent setback and stays in the band, so on a day
  with no real peak the search will pick it.~~ Superseded by the amendment above: with
  the tier at 0, a flat-price day holds the curve, and the ratchet concern goes with it.
- Runtime is unchanged in order of magnitude: 25 candidates over 96 intervals, 5.4 ms
  in CPython and **3.5 s end to end through `pyscript.nibeopt_run`** on the machine.
- The tail of the plan may sit below the target: the horizon ends at −1 with the room at
  20.1 °C on this day, above the floor and inside the last coast. Only the first offset
  is ever written, and every tick replans, so the tail is not a commitment.

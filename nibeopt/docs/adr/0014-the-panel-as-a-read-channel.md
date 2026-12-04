# 0014 — The panel is a read channel, and hot water is the load it reveals

Status: accepted (2026-12-04). Read-only; no policy or planner change.

## Context

The bus carries the refrigerant loop, the outdoor temperature and the water return.
It carries **nothing about the hot water tank**, and the two annunciator bits that
look like they should — `hot_water` (row-1 bit 1.7, "extra hot water") and
`heating_system` (bit 2.3) — are *settings*, not activity: they have read `off` for a
week because nobody toggled the setting.

Meanwhile the pump does charge the tank, and on 2026-12-04 that charge landed in the
second-most expensive hour of the day:

```
13:00  50.5 C   pump off
14:30  48.9 C   decaying, knob at -4, the coast holding
15:23  39.9 C   pump starts -- tank crossed its start point
15:45  52.4 C   nearly charged
16:09  48.7 C   a draw took it back down
16:20  52.8 C   topped up, pump stops at 16:19:39, "earlier than 55"
```

That is why the living room sat at 21.95 °C for the whole of 15:00–16:00 instead of
recovering. [0013](0013-the-sag-and-the-hold.md) read those 56 minutes as the coast
repaying itself across the peak; it was a hot water charge, and the coast had done
its job. The tank load is about 2.4 kWh thermal (~1.2 kWh electric) per charge — a few
percent of a day, but concentrated enough to be worth an entire day's optimisation
gain (~8 SEK) if it lands on a 6.9 SEK hour.

## What the panel gives

`display_row_2` and `display_row_4` share the same shape on every screen, so they can
be read together. Row 4 leads with the **menu number** and carries the clock; row 2
carries the value. Walking the panel on 2026-11-30 and pairing the histories gives:

| menu | meaning | row 2 |
|---|---|---|
| 1.0 | hot water temperature | `  49.7°C` |
| 2.0 | flow temperature | ` 34.6(38.4)°C` |
| 2.1 | curve slope | `     9` |
| 2.2 | curve offset (the knob) | `    -4` |
| 2.3 / 2.4 | min / max flow temperature | `    15°C` / `    55°C` |
| 2.5 | outdoor compensation | `     0` |
| 2.6.x | own curve | submenu |
| 2.7 | return temperature | `  22.1°C` |
| 2.8 | **gradminuter** | `   -20` |

## Decision

- **`core.panel_menu(row4)` reads the menu number**, and nothing keys on the heading
  in row 3: the heading is localised and changes with the menu type (Normal / Utökad /
  Service), and a service menu carries items the others do not. The number is stable.
- **`core.tank_temperature(row2, row4)` needs both facts.** The menu number says which
  screen it is; the bare-value test says the line is a reading. Row 2 is
  `34.6(38.4)°C` on the flow screen, so an actual(setpoint) pair must not be published
  as a tank temperature. When the panel is elsewhere the app publishes `unknown` with
  the menu it saw, rather than a stale number.
- **`core.hours_to_charge(samples, start_c)` is a decay extrapolation, and says so.**
  Least squares over the samples in a four-hour window, requiring three points and
  twenty minutes, returning `None` unless the tank is falling at 0.3 K/h or faster.
  What actually triggers a charge is a draw, which is unobservable, so this is a
  forecast good for hours and never for days.
- **`tank_start_c = 40.0`**, from the measured start at 39.9 °C. The panel's 42 is a
  reference, not the trigger.
- Published as `pyscript.nibeopt_tank_c` (with `menu`, `samples`) and
  `pyscript.nibeopt_dhw_eta` (clock time, `hours`, `tank_c`). Remembered on every
  panel redraw, published once a minute, so the recorder is not flooded by a screen
  that redraws every second.

## Consequences and limits

- **Coverage depends on the resting screen.** The panel is on 1.0 roughly half the
  time, in stretches from fifteen minutes to four hours, and a knob write leaves it on
  the main screen. The fit tolerates the gaps because the tank cools slowly, but a
  charge that starts while the panel is away is seen late or not at all.
- **Nothing is planned against it yet.** The planner still has no hot water term; this
  ADR buys the measurement. The next step is to model a charge window as a hole in the
  heating — the compressor's output goes to the tank and the house gets nothing, at
  that hour's price — so the plan stops scheduling a coast into it.
- **`gradminuter` (2.8) is on the panel too**, and it is the variable behind the hold
  in 0013: reading it would measure the sag instead of inferring it from the room.
  Worth taking next.

# nibeopt — price-aware control for a Nibe VVM300

Status: implemented, measured, and running in `act` on the machine since
2026-12-01. The knob's geometry was measured on the pump, the planner produces a
feasible 24 h plan from live prices and forecast, and it writes the plan's first
offset through the guarded script. heatpump_optimizer is **retired** — its
integration entry and both bridge automations were deleted once nibeopt ran on its
own.

A Home Assistant pyscript app that moves one thing — the VVM300's
*Förskjutning värmekurva* knob — to shift heating into cheap hours. It scores a
bounded set of preheat/coast schedules against the knob's real, quantised range,
enforces a comfort floor, and refuses to write whenever the data, the panel or
another writer makes the plan unsafe.

```
Nordpool 15-min prices ─┐
weather forecast ───────┼─> nibeopt_core.make_plan ─> integer curve offset
room temperature ───────┤   (candidate search, 24 h, 15 min)
outdoor temperature ────┘                 │
                                          ▼
                       script.vvm300_set_heat_curve_displace (curve_step)
                                          │
                                          ▼
                            nibemote2 → VVM300 knob → curve → house
```

## Why it has to be custom

The actuator is one scalar with 18 usable positions, so the optimiser has to work
in the actuator's own units. Whatever plans in continuous kelvin ends up rounding
to something the DP would never choose, cannot price a move, and cannot tell
whether a plan is reachable at all. See `docs/adr/0001-integer-curve-offset.md`.

What that looks like on this hardware:

- **One step = 1.9 K** of flow setpoint, i.e. the curve shifts vertically by
  that much. The VVM300 acts on whole steps.
- **The knob is an absolute encoder, 0–255**, with **12.75 readings per step**. It
  is finer than the thing it controls, and it is not the setting.
- **Base is the reading that means offset 0: 128**, measured. The encoder's 0–255
  spans the pump's whole −10…+10, so all 21 offsets are reachable — but only with
  base 128. A base off the middle silently costs an end of the scale, which is
  exactly what the 133 and 147 guesses did.
- **No readback.** The ESPHome knob number is an optimistic echo of the last
  write. The controller is therefore open loop: it knows what it *asked for*, not
  what the panel shows. A foreign write is detected only by the echo disagreeing,
  and only after a 90 s grace window: the panel applies a new placement on its own
  poll cycle, and measured here the echo lagged our write by about three seconds —
  comparing inside that window demoted `act` to `shadow` on its own first write.
  The cost is a 90 s blind spot after every write.
- **DHW, curve slope, flow limits and gradminuter stay the VVM300's.** None of
  them is written, ever. The one acknowledged exception is display keys, pressed
  only by the calibration tool, by hand, never by the control loop.

## What was measured

On 2026-12-01, by writing known encoder readings with the knob while the emulated
panel sat on menu 2.2 (*Förskj. värmekurva*) and reading the offset back, then
climbing to menu 2.0 for the flow setpoint:

| encoder reading | offset shown | | offset | flow setpoint |
|---|---|---|---|---|
| 0 | −10 | | −4 | 30.1 °C |
| 77 | −4 | | 0 | 37.7 °C |
| 84 | −3 | | | |
| 105 | −2 | | 4 steps = **7.6 K** | |
| 119 | −1 | | | |
| 126, 133 | 0 | | | |
| 255 | +10 | | | |

That gives base 128, 12.75 readings per step, 1.9 K per step, and a reachable
range of the pump's full −10…+10. `test_matches_the_measured_pump` in
`tests/test_quantise.py` is this table turned into a test. The curve table is
anchored on the 37.7 °C reading at 4.1 °C outdoor.

## How it decides

`nibeopt_core.py` — pure Python, no Home Assistant, no nibemote imports.

| stage | what it does |
|---|---|
| `Actuator` | reachable offsets, reading ↔ offset arithmetic, `fit_calibration` |
| `Curve` | outdoor temperature → flow setpoint, as a lookup with linear segments |
| `Plant` | 1R1C house (10 kWh/K refitted against recorder history, 0.23 kW/K from the machine), radiator law with an exponent, Carnot-style COP, `equilibrium_room` — the steady-state question the band is judged on — and `held_kw`, the heat the pump delivers when it is defending a coast floor (`docs/adr/0013`, `0017`) |
| `hold_step_model` / `hold_bias_update` | the baseline: the offset whose equilibrium holds the target, plus a slow integral of the plan's own prediction error, in steps (`docs/adr/0017`) |
| `Comfort` | the owner's three numbers, `comfort_from_limits`: target 21.5 °C at 0.5 SEK/K/h, floor 19.5 °C reachable while coasting, ceiling 22.5 °C, +1.0 K preheat allowance on top of it, band bottom 20.5 °C derived as the midpoint of floor and target (filter tier outside expensive hours) |
| `make_plan` | enumerates candidate schedules drawn around the hold (a constant-offset ladder plus preheat/coast shapes, deduplicated to the distinct ones — 31 on a mild day), simulates each, and prefers the cheapest that leaves the house able to hold the band over any that only holds the floor |
| `decide` | mode, data health, manual override → write / hold with a reason |

A 24-hour plan at 15-minute resolution is about 31 distinct candidates over 96
intervals, 2,976 simulated intervals: 13 ms in CPython and **5.2 s end to end** through
`pyscript.nibeopt_run` on the machine. That size is not an accident: it has to stay
affordable under pyscript's interpreter, which is where it runs. See
`docs/adr/0004-candidate-search-instead-of-dp.md` — and note that this replaced a
dynamic program, so the search is approximate by design.

Economics: electricity is `heat/COP(outdoor, flow) × price`, so a colder curve is
rewarded even at equal price, and preheating is rewarded only when the price ratio
pays for the extra heat. Coasting is bounded twice over: the band governs normal operation, and during an
expensive stretch the permitted range widens to the floor, because that is what a
coast is for (see `docs/adr/0006` and `0007`). Inside the band the temperature is not
free — 0.5 SEK per kelvin-hour below the target — otherwise the cheapest plan
is always the coldest allowed one and the knob ratchets down a step a day. A step
change costs 1.0 SEK — the same whatever the distance, because the write is one absolute
placement — and reversing direction costs another 0.5 SEK, since coming back up is what
asks the compressor to start again (`docs/adr/0019`). Short cheap gaps are merged so the
knob does not flap. Once the plan has decided, it writes the
offset the shape asks for **now**, however far that is from where the knob sits: the
plan is recomputed every quarter hour, so a coast that waits for the knob to walk to it
is a coast that starts late, and every rung of that walk was another write
(`docs/adr/0018-the-knob-moves-as-far-as-the-plan-wants.md`). What still bounds movement
is the dwell gate below and the fees a write and a reversal cost the search.

The knob is a *target*, not an actuator. Lowering the offset moves the flow setpoint the
machine's own controller aims at, and the heat follows over tens of minutes while its
gradminuter integral pays itself off: `flow_lag_min` (45 min) walks the applied flow toward
the commanded one, so a coast commanded at the moment the price rises buys the first part
of the block at hold prices. That is why a coast starts `coast_lead_min` (90 min) *before*
the expensive stretch and only returns at its end — the mask is extended backwards, never
forwards (`docs/adr/0020`).

Forwards was measured too, and it lost: `coast_trail_min` (0, off) keeps the coast running
past the block's end, and every rung of it costs arbitrage — 24.72 → 20.69 SEK/day from 0 to
180 min — while buying 0.6 K of floor and 0.6 K of swing, which the box already grants. The
1.67 h of runtime above 5 SEK/kWh seen after the 2026-12-14 block is the machine's own
integrator catching up, not a mask drawn a quarter hour short (`docs/adr/0021`).

The coast is graded, and the thresholds are read off a 3 h moving average of the
prices (see `docs/adr/0008-graded-coast.md`):

| tier | threshold | offsets | what it answers |
| --- | --- | --- | --- |
| deep | p80 of the smoothed series | −2 to −4 | the evening peak |
| mild | p40 of the smoothed series | 0 | the morning ramp: the band applies and the target is charged, but nothing is deflected |
| preheat | 4 h and 8 h before a deep stretch, while it is cheap | 0, +2, +4 | buying the coast first |

The mild tier used to deflect one step and no longer does. It was calibrated on the
model, which had one step holding the band while saving energy; six days of `act` to
2026-12-10 measured the pump instead, and the compressor's duty cycle on offset `−1`
was **52%**, the same as `0`, where `−2` gave 39% and `−3` 34%. One step of deflection
is a step the house cannot feel (`docs/adr/0008-graded-coast.md`), so the shallowest
rung is `−2`.

The preheat steps have to be this strong: at +2 the plant refills at about 0.1 K/h, so
four hours of it is half a kelvin, while eight hours of +4 is the kelvin and a half a
peak costs. The +1 K band allowance looks the same 8 h ahead, or it expires half way
through the preheat it generated. On a 1.0 / 8.0 / 1.2 SEK day the plan heats at +4
for eight hours and then holds −4 across the whole peak, for 83.01 SEK against 89.92
for the four-hour version.

The graded candidate runs deep where the deep mask holds, mild where the mild mask
holds, and holds the curve otherwise. On a live day (2026-12-10, prices 2.21–3.30 SEK
and −0.4 °C outdoor) that is `0` right through the afternoon and night and `−4` from
06:00 to 10:45, for 89.18 SEK against 93.68 for holding the curve: 4.49 SEK, and the
room gives up 1.3 K while it coasts. Smoothing is what keeps the mask describing a
trend: without it the mask follows every ±0.03 SEK wobble and the knob flaps all
morning.

**Everything is drawn around the hold, and a coast is bounded by a budget in kelvin.**
`hold_step_model` bisects the reachable offsets for the one whose equilibrium holds the
target at the horizon's outdoor temperature, and that is the centre every candidate is
drawn around — the baseline, the preheat above it, the coast below it. Before ADR-0017
the centre was offset 0, the pump's own curve: on any day the curve did not hold the
house, every shaped candidate's quiet hours were out of band, so it lost to a constant
setback and the plan came out flat.

A coast may spend `coast_max_drop_k` (3.0 K) below the hold's own equilibrium before the
machine is assumed to stop it, and past that the pump holds the room and pays whatever
that hour costs (`docs/adr/0013`, `docs/adr/0017`). The old budget was 7 kWh of "sag",
one 2026-12-04 measurement doing two jobs: in energy it moved whenever the capacity was
refitted, and anchored on the curve it sat above the room in cold weather, where the
model then claimed that a deeper offset heats the house *more*.

Depth is a menu — `hold − 1` to `hold − 7` — truncated to `coast_depth_cold` (2) below
`coast_min_outdoor_c` (−8 °C), because a cold snap is not a coast. Seven steps is 13.3 K
of flow: 28.5 °C at −2.6 °C outdoor, and a −7 settles 5.5 K below the hold, so a deep rung
is a dip for a peak rather than a place to live.

The baseline also learns, slowly: `pyscript.nibeopt_hold_bias` integrates the plan's own
prediction error (the room it said, against the room the sensor reports) in steps, with a
0.15 K deadband and a 3-step limit, only in `act`. That is what corrects the model's
0.7–0.9 K bias and the moved sensor without a refit, and it is why the sensor's new
position is a tuning question rather than a code change.

Anchoring that floor on the *hold* rather than on where a plan happens to start is
what makes the trade two-sided: a kelvin of preheat is a kelvin more coast, so the
plan will heat hard in a cheap hour to empty a dear one. Depth becomes a *rate*
control — −4 covers a two-hour peak, −2 a long ramp — and the budget decides which
hours a coast can reach.

Two details make that comparison honest, and both are in `docs/adr/0009-mass-and-depth.md`:

- `Comfort.cost` prices "may I dip below the band here" and "is being below the target
  free here" separately. Both are suspended on a deep coast; only the first is
  suspended on a mild tilt, which is what stops a flat price day from becoming a
  permanent setback.
- The offset a plan leaves behind must settle at or above the floor — but only when the
  horizon ends outside a coast. A plan still coasting into an expensive stretch at the
  edge of the horizon is doing its job (`docs/adr/0012-two-strikes-and-the-tail.md`).
- The band is judged on the equilibrium the plan chooses to sit at, not on the coldest
  point of its simulated room trace. With a 43 h time constant the room is still
  recovering when the horizon ends, and the trace test made every deep coast look like
  living below the band.

**A write has to be worth making.** Six days of `act` to 2026-12-10 were 52 writes,
24 of them within ninety minutes of the previous one, five of those inside a single
hour and a quarter alternating between two offsets; the knob spent 117 of 138 hours on
`0` or `−1` and the compressor's duty cycle was the same on both. So the policy now
asks the plan what the move is worth: `hold_cost` is the horizon priced with the knob
left where it is, by the same machinery as every candidate, and inside a one-hour dwell
after a write a change has to beat it by a krona. Two exemptions, both deliberate: a
return toward the curve is always allowed, because leaving the house cold on a timer is
worse than any flapping, and a single step away from it is never written at all
(`docs/adr/0015-writing-less.md`).

## What it measures

The knob is an output; whether the pump then ran in the cheap hours is the question, so
the app weighs it. Every compressor transition banks the stretch that just ended at the
tariff it began under, into two accumulators — the pump's own minutes and the clock's —
and `pyscript.nibeopt_arbitrage` is the plain mean of the day minus the mean the pump
actually paid. Transitions rather than sampling, because the tick runs every quarter
hour and the compressor cycles several times inside one. It is reported as `unknown`
below half an hour of runtime: a quarter of an hour that happened to fall in a cheap
interval would print 4 SEK/kWh and teach the owner to ignore the number. The six days
that motivated all of the above measured **0.00 SEK/kWh** — 139 hours of runtime at
2.72 against a plain mean of 2.72.

The day figure answers "did today go well". `pyscript.nibeopt_arbitrage_24h` answers the
same question at any minute of any day: the app banks every stretch the compressor ran
(`[end, price, minutes, running]`) and re-prices the **last 24 hours** on each tick —
runtime-weighted price against the same window's plain mean, plus `headroom`,
what those same runtime hours would have cost in the window's cheapest quarters. It
carries `series`, one row per quarter hour of `{t, price, run}`, which the dashboard
draws as prices behind columns of what the pump actually paid. No history is needed
beyond the persisted rows, so it survives a restart and reads correctly on a day with a
midnight price change. It reports `unknown` until the window holds half an hour of
runtime, for the same reason the day figure does.

## Seeing the plan

`pyscript.nibeopt_plan` carries the whole horizon as `series`: one JSON row per
15-minute interval with the planned offset, the modelled room temperature, the
price and the outdoor temperature. The heating dashboard plots it with
`apexcharts-card` (a stepline for the offset on the left axis, the room on the
right, prices as background columns) over a 25 h window anchored to the current
hour, so the plan is visible from now to the end of the horizon.

A flat offset line is a real answer, not a missing series: the planner picks the
cheapest candidate, and "sit on the curve" still wins on a day with no price structure
worth answering. What it should never do is stay flat through a visible ramp — check
`pyscript.nibeopt_plan`'s `candidates` attribute for what it chose from, and the price
columns behind the step line for whether the plan is answering them.

## Modes

`input_select.nibeopt_mode` (helper, options in this order, initial `shadow`):

| mode | behaviour |
|---|---|
| `off` | no writes, no advisories; the plan is still computed and published |
| `shadow` | plan published, nothing written — the default after every restart |
| `advise` | as shadow, with the offset it would have written advertised |
| `act` | the plan's first offset is written to the knob |

Anything unknown reads as `shadow`, so a renamed helper fails closed.

## Interface

Reads: `sensor.nordpool_kwh_se3_sek_3_095_025` (`raw_today`/`raw_tomorrow`),
`weather.ekvagen` via `weather.get_forecasts`, `sensor.vardagsrum_temperature`,
`sensor.nibe_vvm300_f2025_outdoor_temperature`, `binary_sensor.nibe_vvm300_display_polled`,
`switch.nibe_vvm300_enable_display_emulation`, `sensor.nibe_vvm300_display_row_4`,
`sensor.nibe_vvm300_display_row_2`, `number.nibe_vvm300_display_knob`,
`binary_sensor.nibe_vvm300_compressor_running` (the only measurement of what the plan
did, counted on its transitions), `input_number.nibeopt_dhw_charge_start` and the three
temperature helpers `input_number.nibeopt_target_c`, `nibeopt_temp_min` and
`nibeopt_temp_max`.

Writes: `script.vvm300_set_heat_curve_displace` with `curve_step`, and its own
published entities. It never touches DHW, the curve slope, flow limits or the knob number directly.

Publishes (as `pyscript.*` entities, so no template helpers are needed):

| entity | contents |
|---|---|
| `pyscript.nibeopt_curve_offset` | the offset actually commanded, `state_class: measurement` — the durable record that outlives the recorder's retention; it appears after the first write, because before that there is nothing truthful to publish |
| `pyscript.nibeopt_plan` | the offset the plan wants now; attributes carry `series`, a JSON array of `{t, offset, room, price, outdoor}` for every interval — that is what the dashboard chart plots — plus `origin_step`, cost, feasibility, the cheapest candidates, notes, the decision reason, `target_c` / `band_low` / `band_high` / `floor` as the geometry that actually ran, `core_fingerprint` and the `instance` load time |
| `pyscript.nibeopt_predicted_cost` | plan cost in SEK over the horizon |
| `pyscript.nibeopt_holding` | `on` when the controller is deliberately not writing, with the reason as an attribute |
| `pyscript.nibeopt_advisories` | count with the messages in an attribute |
| `pyscript.nibeopt_calibration` | `base,readings_per_step` once measured |
| `pyscript.nibeopt_stale` | `on` when this context is running code older than the files on disk, and refused to act |
| `pyscript.nibeopt_tank_c` | hot water temperature off the panel (menu `1.0`), or `unknown` with the menu it saw instead — that is the only place the tank exists |
| `pyscript.nibeopt_dhw_eta` | `charging` while the pump fills the tank, a clock time when the decay reaches the charge point inside six hours, `unknown` otherwise |
| `pyscript.nibeopt_arbitrage` | the day's achieved arbitrage in SEK/kWh: the price the compressor actually ran at, subtracted from the plain mean of the day. Positive means the plan is buying cheap hours, and `0` means the knob is moving without the pump following. Attributes carry both prices, the runtime and clock hours behind them, the SEK estimate, and any coverage it had to skip |
| `pyscript.nibeopt_arbitrage_24h` | the same arbitrage over a window that slides instead of over the day: state is SEK/kWh or `unknown`, attributes carry `window_h`, clock and runtime hours, `skipped_h` for stretches banked without a price, both prices, the kWh behind them, `saving_sek`, `headroom_price` / `headroom_sek` (the same runtime in the window's cheapest quarters) and `series`, a JSON array of `{t, price, run}` per quarter hour that the dashboard chart plots |
| `pyscript.nibeopt_arb_rows` | the ledger behind that window: state is the number of stretches kept, attributes `span_h`, `last_end` and `path`. A count and not the rows, because a state is capped at 255 characters — the stretches live in `/config/pyscript/nibeopt-arb-rows.json` (`docs/adr/0022`) |
| `pyscript.nibeopt_runtime_h` | compressor hours so far today, which is what the arbitrage is weighted over |
| `pyscript.nibeopt_hold_bias` | the slow correction to the hold, in steps, persisted across reloads |
| `pyscript.nibeopt_stretch` | the offset currently held and what the room has done with it: `offset`, `room_start`, `room_now`, `drop_k`, `budget_k`, `outdoor_c`, and the hours as its state — the evidence the descent budget is argued from |
| `pyscript.nibeopt_stretch_last` | the last held offset that *finished*: same attributes plus `room_end` and `ended`, because the number worth having is the one at the end of a stretch and the running one resets when the plan writes its next offset |

The charge point the forecast measures against is `input_number.nibeopt_dhw_charge_start`
(30–55 °C, default 40 from the measured start at 39.9), so it can be moved from the
heating page without a code edit. It is a threshold for the forecast, not a setting on
the pump: nothing here writes to hot water, and forcing an earlier charge is a panel
setting only the owner can change.

## The temperatures are the owner's

Three helpers decide the comfort geometry, and all three are sliders:
`input_number.nibeopt_target_c` (hold this), `nibeopt_temp_min` (the coldest a coast may
reach, and a hard bound) and `nibeopt_temp_max` (the warmest, before the 1.0 K preheat
allowance). `core.comfort_from_limits` turns them into a `Comfort` every tick, deriving
the band's lower edge as the midpoint of the floor and the target, so the defaults
19.5 / 21.5 / 22.5 are exactly the geometry the code used to hard-code — 20.5 band
bottom, 22.5 ceiling, 23.5 with preheat — and moving the target moves the whole shape.

They are read on every tick, and each one also carries a `@state_trigger`: a moved
slider replans within the price trigger's two-minute throttle, and a flipped mode
dropdown ticks at once, unthrottled, because `off` and `shadow` exist to stop writes and
should not wait for the quarter hour.

They exist because every comfort decision is made in the **room sensor's units**, and
that sensor is not in the room: it sits on an outside wall, away from the fireplace,
where it reads colder than the house. A sensor biased a kelvin cold makes the model's
predicted room biased the same way, so the plan chases a target the room already has and
the knob walks up to its warm end. There is no separate bias term to fit; the three
numbers are the correction, expressed where the owner can move them.

Nothing about it is unsafe. The sliders only decide which offset the planner prefers —
the actuator is still one integer from −10 to +10, the write path is still the script,
and `act` is still a mode the owner has to select. What they cannot do is break the
tick: a missing helper falls back to the configured default, and a crossed pair (a
minimum above the target, a target under the floor) is put back in order inside
14.0–26.0 °C with 0.5 K of margin either side of the target, so the planner never sees
an inverted band. See `docs/adr/0016-the-temperatures-are-the-owners.md`.

Services are called through `service.call(domain, service, ...)`, never as
`getattr(script, name)(...)`: pyscript resolves a literal `domain.service(...)` call
at compile time, but a bare name lookup for `script` fails at runtime with
`name 'script' is not defined`, which is how the first `act` write was lost.

Hold reasons: `mode_off`, `mode_shadow`, `mode_advise`, `unchanged`, `one_step`,
`immaterial`, `stale_room`, `prices_incomplete`, `emulation_off`, `display_not_polled`,
`setting_screen`, `manual_override`, `no_room_data`, `no_prices`,
`write_rejected`. A running `probe` is not a hold: it overrides the plan and writes its
own offset, and says so as `reason: probe` with an advisory. Holding is normal; only `manual_override` also demotes the mode
to `shadow`, and that needs the knob echo to disagree on **two consecutive ticks**, past
a 90 s grace window measured against a clock the app keeps in memory. One reading is not
evidence: the panel takes a few seconds to apply a placement, and a sibling context
evaluating inside that window demoted the controller on its own write twice in one day
(`docs/adr/0011-self-demotion.md`, `docs/adr/0012-two-strikes-and-the-tail.md`).

## Deployment

Manual copy, matching how the other pyscript apps are installed. `configuration.yaml`
must allow imports for the module copy:

```yaml
pyscript:
  allow_all_imports: true
```

| from | to |
|---|---|
| `nibeopt_core.py` | `config/pyscript/modules/nibeopt_core.py` |
| `pyscript/nibeopt.py` | `config/pyscript/nibeopt.py` |
| `pyscript/vvm300-calibrate.py` | `config/pyscript/vvm300-calibrate.py` |
| `ha/vvm300_set_heat_curve_displace.yaml` | over the existing script, Edit in YAML |
| `ha/input_select.nibeopt_mode.yaml` | the mode helper, created by hand |
| `ha/input_number.nibeopt_temp.yaml` | the three temperature helpers, created by hand |
| `ha/heating-plan-dashboard.json` | the `heating-plan` dashboard, applied through the HA MCP; kept here as the record of what is deployed |

Then reload the pyscript **config entry**, not the service:

```
homeassistant.reload_config_entry   entry_id: <pyscript's entry id>
```

`ha_get_integration` with `query: "pyscript"` returns the id. **Only changed files are
reloaded**: if the files on disk are byte-identical to what is already loaded, the reload
is a no-op and a stale context keeps answering. That is not a hypothesis — on 2026-12-03
three reloads in a row left an ancient planner publishing, and touching one line of the
app replaced it. So after a reload, check that the code actually running is the code you
wrote: `pyscript.nibeopt_plan` carries `core_fingerprint`, built from the module's own
defaults and a revision:

```
rev2026-12-13c/cap10.0/env0.23/drop3.0/depth7to7/pre2/ladder10/mildq40.0/cold-8.0/smooth12/move1.0/start0.5/lag45.0/lead90.0/trail0.0/horizon24.0
```

A fingerprint that does not match, or a `notes` count of candidates the current code
cannot generate, means a previous context is still answering (see
`docs/adr/0010-stale-context.md`). `pyscript.reload` is not equivalent: it only reloads
files whose mtime changed, and it leaves the previous load's triggers running.

`make test` runs the 135 core tests. `make deploy-notes` prints the table above.

## Commissioning

1. **Shadow.** Leave the mode at `shadow` for a few days. Compare
   `pyscript.nibeopt_plan`'s offsets against what you would have done, and watch
   `pyscript.nibeopt_holding` for reasons you did not expect. Nothing is written.
2. **Calibrate.** Already done once, by hand, for the measurement above. To redo
   it: put the display on menu 2.2 and run `pyscript.vvm300_calibrate` (Developer
   Tools → Actions). It refuses unless the mode is `off`, the emulator is armed
   and the panel is polled. It writes the encoder readings, reads the offset back,
   publishes `pyscript.nibeopt_calibration`, logs the samples and residuals, and
   sets `input_number.vvm300_knob_base` to the fitted base. That last step
   matters: if the script's base and the planner's base disagree, every write
   looks like a foreign write to the override detection. Spread the readings
   across the range — five samples near the middle only bound the fit to half a
   step, because the panel shows whole offsets.
3. **Act.** Switch to `act`. The first write lands within 15 minutes. Watch the
   knob number, `pyscript.nibeopt_curve_offset` and the room.
4. ~~Retire heatpump_optimizer~~ Done 2026-12-01: the write automation, the state
   publishing automation and the integration entry are deleted, and its entities
   are gone. nibeopt never depended on any of it
   (see `docs/adr/0003-sole-writer.md`).

## pyscript does not import modules — it interprets them

pyscript compiles the source of anything under `pyscript/` and `pyscript/modules/`
through its own AST evaluator, so `nibeopt_core.py` runs under that interpreter,
not under CPython. Three consequences, each learned by loading it on the machine:

1. **The language is a subset, and part of it fails silently.** No generator
   expressions, no `key=lambda`, no f-strings with format specs; no `@property`
   (the attribute reads back as the getter object), no `@classmethod`, no
   `super()`, and `__post_init__` never runs. A name read but never bound is the
   same kind of failure — a live `hold_bias_steps=bias` with no `bias` in scope
   raised `NameError` inside the quarter-hour tick and published nothing — so
   `tests/test_pyscript_subset.py` resolves every global with `symtable` and
   allows only what pyscript injects. It enforces all of that, because the
   failures only appear on the machine: `@property` is what broke the first live run. See
   `docs/adr/0005-module-shape-driven-by-pyscript.md`.
2. **`task.executor` is unusable.** It rejects everything pyscript has wrapped,
   which is every function in the app *and* every function imported from a
   module. There is no way to hand the planner to a thread.
3. **`pyscript.reload` can leave the previous module's time triggers alive.** A
   reload re-imports the app, but the older module's cron and startup handlers keep
   firing, so two versions of the controller run their own quarter-hour ticks. The
   older one republished its own attribute set on top of the newer one — which is
   how a chart reading a new attribute went blank again a few minutes later. Every
   load now stamps `pyscript.nibeopt_instance` with its load time, and a tick from a
   strictly older instance returns without publishing or writing.
4. **A state read right after a state write can return the old value.** pyscript's
   cache is not guaranteed to reflect `state.set` on the next read. Anything measured
   against our own recent action — the echo grace window above all — must use a clock
   the process keeps in memory, with the state entity as the across-restart fallback.
5. **A context that survives a reload keeps its own idea of the code.** `pyscript.reload`
   leaves the previous load's triggers registered, and those run the app code they
   loaded; a module object, by contrast, is updated in place, so an old app can read a
   new module. The result is a plan that looks current and is not. The app now refuses
   to run when its files are newer than its own load time, publishes `core_fingerprint`
   so the mismatch is visible, and is deployed by reloading the config entry rather
   than the service. See `docs/adr/0010-stale-context.md`.
6. **`hass.config.path(...)` does not work.** It raises `NameError: name 'hass.config'
   is not defined`, and if you catch only the exceptions you expected, your guard takes
   the whole tick down with it. Paths are literals under `/config` here.
7. **Numeric loops cost orders of magnitude more than CPython.** Measured on this
   machine: **29,627 interpreted iterations per second**, against millions in
   CPython. That is why the planner enumerates candidates (2,304 sample-steps,
   about 0.08 s) instead of running a dynamic program (470k iterations, ~16 s) —
   the measurement is what settled the question, and a plan now completes between
   quarter-hour ticks with room to spare.

## Known limits

- **The model is hand-set.** `Plant` defaults are consistent with the
  measurement, and the envelope was refitted on 2026-12-01 from the machine: at offset
  0 with 4.6–5.5 °C outdoor the room sat at 21.6–21.9 °C, which 0.23 kW/K reproduces and
  0.25 does not. One step is worth about 1.1 K of steady-state room temperature here.
  It is still one mild evening, not a fit: the recorder keeps 10 days and the room
  sensor only exists since 2026-11-25. Raise `purge_keep_days` and let `pyscript.nibeopt_curve_offset` accumulate
  statistics; refit later.
- **One step is coarse, and the descent budget is a claim, not a measurement — but it
  now has a measurement behind it.** Probed 2026-12-12 22:52–01:52: offset −7 (the hold
  is −3, so depth 4) held for three hours at −2.3…−2.6 °C outdoor took the room from
  18.55 to 18.01 °C — **0.55 K against the 2.0 K budget**, falling 0.27 K/h then
  0.13 K/h as it settled. The same offset modelled from 18.62 gives 0.82 K, so the
  radiator law over-predicts the sag at depth by about 40 %, and its own equilibrium
  for −7 is 13.5 °C, which three hours does not come close to. Read twice: the budget is
  conservative rather than binding, and the model is pessimistic at depth — it will
  refuse a coast the house would have tolerated. What one mild night cannot say is how
  a −10 °C night answers. The budget went to 3.0 K anyway (ADR-0019), because the closed
  loop shows the depth menu stops binding at 3 K and the comfort is identical.
- **The model's own equilibrium is 0.7–0.9 K cold at 1–3 °C outdoor.** Measured
  2026-12-04: offset 0 held 22.3 °C where the model predicts 21.39 °C, so the hold a
  coast lands on is that much too low: the plan glides to ~20.7 °C where the house
  stops at 21.8, which leaves it over-confident at the start of a plan and
  under-charging the hold when the house pins early. This is the one thing left to
  fix, and it is a refit of the curve or of `envelope_kw_per_k`, not another anchoring
  rule. No single curve shift reconciles the 1–3 °C anchor with the 4.6 °C one, which
  suggests the machine holds a near-constant room of its own accord.
- **The thermal mass is a fit, not a measurement.** Four days of night-time history
  prefer a longer time constant than 26 h but cannot pin it down (capacity and
  envelope trade off along a ridge; 10 kWh/K sits mid-ridge). An offset held for six
  hours with the room watched would settle it.
- **The geometry is one measurement, on one pump.** Base 128 and 12.75 readings
  per step fit all ten samples, but five of them are interior and the panel only
  shows whole offsets, so the fit is under-determined by construction. If a write
  ever lands a step off, re-measure with samples at 0 and 255.
- **Nothing is closed loop on the offset itself.** The pump never reports the
  offset except as text on menu 2.2, so the controller believes its own echo.
- **DHW is observable now, and still not planned.** The bus carries nothing about the
  tank, but the panel does: menu `1.0` shows the hot water temperature, and the app
  publishes it as `pyscript.nibeopt_tank_c` together with a decay forecast to the
  charge point (`pyscript.nibeopt_dhw_eta`) — see
  `docs/adr/0014-the-panel-as-a-read-channel.md`. Measured 2026-12-04: a charge starts
  near 40 °C, stops short of 55 °C, and cost 56 minutes across the 6.91 SEK peak in an
  hour when the plan had the knob coasting and expected nothing to run. The plan does
  not yet treat a charge as a hole in the heating, and it cannot move one: forcing an
  earlier charge is a panel setting, which nibeopt may only ask the owner to change.
  Coverage is opportunistic but self-healing: the panel returns to menu 1.0 about
  thirty minutes after the last key press (measured: eleven instances of 30.2–30.8 min
  in a week, worst two hours), so a knob write blinds the reading for half an hour and
  it comes back on its own. The forecast names a charge in progress rather than
  extrapolating through it, and gives up beyond six hours.
- **Open loop.** An ESP reboot, a silent write failure or a manual knob turn is
  only visible as an echo mismatch, and only if something else changes the echo.
- **Staleness detection is best-effort.** If pyscript cannot supply an entity's
  `last_updated`, a numeric reading that stopped updating looks fresh; only
  `unavailable`/`unknown` are caught.
- **pyscript is not quite Python.** It removes the `open` builtin, so file work goes
  through the `os` module; and Home Assistant refuses a state longer than **255
  characters**, so anything a list would be is a file, not a state. Both bit the arbitrage
  ledger on 2026-12-15, once each, and both are worth knowing before writing the next one
  (`docs/adr/0022`). The file is not covered by a Home Assistant backup unless `/config` is.

## Open items

- ~~Measure base, readings per step and K per step.~~ Done 2026-12-01.
- Read the offset back automatically instead of believing the echo: menu 2.2 is
  reachable by key press, which the control loop is not allowed to do, so this
  needs a decision.
- What the curve looks like away from 4.1 °C outdoor, which needs a cold snap and
  a repeat of the menu-2.0 reading.
- Fit the plant from accumulated statistics; the hand-set numbers are placeholders.
  Half of this is now done live: `pyscript.nibeopt_hold_bias` integrates the model's own
  error instead of waiting for a refit (ADR-0017). The capacity and the envelope still
  are not fitted.
- Run the same probe on a cold night. One 2026-12-12 stretch (−7 for 3 h at −2.5 °C
  outdoor, 0.55 K of a 2.0 K budget) says the budget is conservative; it does not say
  what −10 °C does, which is when the machine's own controller is most likely to push
  back. `pyscript.nibeopt_probe(depth=6, hours=4)` in `act`, then read
  `pyscript.nibeopt_stretch_last`.
- Decide whether the DHW priority windows are worth modelling once `act` data exists.
- Refit the base curve or the envelope against 2026-12-04, where offset 0 held
  22.3 °C at 1.5 °C outdoor and the model predicts 21.39 °C. Until then every plan
  starting above equilibrium reports a sink the house does not have.
- Settle whether the cutoff between a coast and a cold snap — the machine's own
  controller taking over — is sharp at 1–3 °C outdoor or a function of the outdoor
  temperature. One day is one point.
- Revisit the comfort weights once a winter of plans exist.

## Layout

```
nibeopt/
├── nibeopt_core.py      quantiser, curve, plant, planner, policy — the whole decision
├── pyscript/
│   ├── nibeopt.py       the app: reads entities, plans, decides, writes
│   └── vvm300-calibrate.py  one-off measurement, never imported by the app
├── ha/                  the script replacement, the mode helper and the temperature helpers
├── tests/               135 tests: quantiser, plant, planner, policy, panel, arbitrage,
│                        comfort limits, hold and descent budget
├── docs/adr/            twenty-two decisions worth not re-litigating
└── GLOSSARY.md          the vocabulary: curve offset, step, reading, base, hold
```

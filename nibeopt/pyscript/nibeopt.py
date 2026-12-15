"""nibeopt — price-aware curve-offset control for a Nibe VVM300.

Home Assistant pyscript app. Every decision comes from ``nibeopt_core``; this
file only reads entities, calls the planner, publishes what it decided, and
writes the knob through the guarded script.

Deployment (manual copy, matching how the other pyscript apps are installed):

    nibeopt/nibeopt_core.py        -> config/pyscript/modules/nibeopt_core.py
    nibeopt/pyscript/nibeopt.py    -> config/pyscript/nibeopt.py
    nibeopt/pyscript/vvm300-calibrate.py -> config/pyscript/vvm300-calibrate.py

``configuration.yaml`` needs imports enabled for the module copy to load:

    pyscript:
      allow_all_imports: true

Everything the app publishes is a ``pyscript.*`` entity, so no template helpers
are needed. The single hand-made helper is ``input_select.nibeopt_mode`` with
the options off / shadow / advise / act.

It never writes DHW, the curve slope, flow limits or display keys. It writes
exactly one thing: the curve offset, through
``script.vvm300_set_heat_curve_displace`` with the ``curve_step`` field.
"""

import json
import re
from datetime import datetime, timedelta, timezone

try:
    import os
except ImportError:  # pragma: no cover - pyscript without imports enabled
    os = None

import nibeopt_core as core

CONFIG = {
    # entities
    "price_entity": "sensor.nordpool_kwh_se3_sek_3_095_025",
    "room_entity": "sensor.vardagsrum_temperature",
    "outdoor_entity": "sensor.nibe_vvm300_f2025_outdoor_temperature",
    "outdoor_fallback_entity": "sensor.utomhus_temperature",
    "weather_entity": "weather.ekvagen",
    "mode_entity": "input_select.nibeopt_mode",
    "emulation_switch": "switch.nibe_vvm300_enable_display_emulation",
    "polled_entity": "binary_sensor.nibe_vvm300_display_polled",
    "screen_row_entity": "sensor.nibe_vvm300_display_row_4",
    "knob_entity": "number.nibe_vvm300_display_knob",
    "write_script": "vvm300_set_heat_curve_displace",
    # The panel, as a read channel for the one thing the bus does not carry: the hot
    # water temperature. Row 4 leads with the menu number and row 2 carries the value,
    # so the number says which screen it is -- the heading on row 3 changes with the
    # menu type and a service menu carries items the others do not.
    "tank_row_entity": "sensor.nibe_vvm300_display_row_2",
    "menu_row_entity": "sensor.nibe_vvm300_display_row_4",
    "tank_menu": core.PANEL_MENU_HOT_WATER,
    # The compressor's own run signal. It is the only measurement of what the plan
    # actually did: the knob is our output, and whether the pump then ran in the cheap
    # hours instead of the dear ones is the whole question.
    "compressor_entity": "binary_sensor.nibe_vvm300_compressor_running",
    # A rough electrical draw while the compressor runs, used only to turn the achieved
    # arbitrage into a SEK figure. The plant is not metered: this is an F2025-6 whose
    # input sits around 1.8 kW at these outdoor temperatures, and the number is published
    # as an assumption next to the result rather than as a measurement.
    "electric_kw": 1.8,
    # The rolling window the dashboard plots, and the walk of it: a day plus slack, so
    # the series is complete at both edges while the window itself is exactly 24 h.
    "arb_window_h": 24.0,
    # Where the stretches themselves are kept. Not a state: the ledger is a list, and
    # a state string stops at 255 characters. A day and a bit of stretches is a few
    # kilobytes of JSON, rewritten each bank, which is cheap enough for the tick.
    "arb_rows_path": "/config/pyscript/nibeopt-arb-rows.json",
    # Where the machine starts a charge. Measured 2026-12-04: the pump started at a
    # tank of 39.9 C, so the panel's "42" is an upper reference, not the trigger.
    "tank_start_c": 40.0,
    # ...and the threshold is an input_number, so it can be moved from the heating page
    # without a code edit. It is the point the forecast measures against, not a setting
    # on the pump: nothing here writes to the VVM300 but the curve offset.
    "tank_start_entity": "input_number.nibeopt_dhw_charge_start",
    # The panel returns to menu 1.0 by itself after about thirty minutes of no key
    # presses (eleven instances of 30.2-30.8 min in a week, and the longer gaps are
    # multiples of it, worst two hours). So a write blinds the reading for a while and
    # then it comes back on its own; nothing here has to restore the screen. Forty-five
    # minutes of silence is the point where the last reading stops being current.
    "tank_max_age_s": 2700.0,
    # One sample a minute, not one per redraw. The panel redraws about once a second,
    # which made a "four hour window" seven minutes of one-second samples and a slope
    # that was mostly rounding.
    "tank_sample_s": 60.0,
    # Beyond this the decay extrapolation stops being a forecast: somebody will have
    # had a shower first. Six hours still covers the evening peak.
    "tank_horizon_h": 6.0,
    # timing
    "interval_h": 0.25,
    "interval_min": 15,
    "horizon_h": 24.0,
    "max_room_age_s": 2400.0,
    "min_price_coverage_h": 12.0,
    # Anti-flap: how long after a write the plan has to beat simply keeping the knob
    # where it is, and by how much. Both are here rather than only in the core so the
    # owner can loosen them from a config edit if a real forecast needs moving sooner.
    "min_dwell_min": 60.0,
    "min_move_gain_sek": 1.0,
    "forecast_cache_s": 1800.0,
    "price_trigger_throttle_s": 120.0,
    # actuator, until the calibration run replaces it
    "step_k": core.STEP_K,
    "base": core.DEFAULT_BASE,
    "readings_per_step": core.READINGS_PER_STEP,
    # model, hand-set for v0
    "room_capacity_kwh_per_k": 10.0,
    # How much stored heat a coast may spend before the VVM300's own controller stops
    # it and holds the room (ADR-0013). Measured 2026-12-04: 0.7 K of glide over two
    # and a half hours, which is this many kWh at the capacity above.
    # The coast budget, in kelvin below the hold (ADR-0017). The old 7 kWh "sag" was one
    # 2026-12-04 measurement doing two jobs, and anchored on the curve it claimed a
    # deeper offset heats the house more. 2.0 K is what the probe service exists to move.
    "coast_max_drop_k": 3.0,
    # The slow estimator that corrects the model's own error, in steps per kelvin-hour
    # and clamped to a few steps. It is the "measured" half of the baseline: the model
    # gives the feedforward, this integrates what the plan predicted against what the
    # room did.
    "hold_bias_gain": 0.04,
    "hold_bias_limit": 3.0,
    "hold_bias_deadband_c": 0.15,
    "envelope_kw_per_k": 0.23,
    "radiator_kw_per_k": 0.109,
    "radiator_exponent": 1.3,
    "cop_carnot_fraction": 0.42,
    "curve_points": core.Curve().points,
    # The three numbers the owner has an opinion about, as helpers, so they can be
    # moved from the heating page without a code edit: the temperature to hold, the
    # coldest the house may get while the pump coasts, and the warmest it may get
    # before the preheat allowance is added on top. The band's lower edge, which
    # governs normal operation, is derived between the floor and the target
    # (core.comfort_from_limits), so these defaults are exactly the geometry that
    # used to be hard-coded here: 19.5 / 21.5 / 22.5 gives a 20.5 band bottom.
    #
    # They exist because the room sensor was moved to an outside wall and further
    # from the fireplace, which reads a kelvin or so cold: every comfort decision is
    # made in the sensor's units, so the numbers have to be settable in those units.
    "target_entity": "input_number.nibeopt_target_c",
    "temp_min_entity": "input_number.nibeopt_temp_min",
    "temp_max_entity": "input_number.nibeopt_temp_max",
    "target_c": 21.5,
    "temp_min_c": 19.5,
    "temp_max_c": 22.5,
    "preheat_allowance": 1.0,
    "weight_target": 0.5,
    "move_penalty": 1.0,
    "start_penalty": 0.5,
    "flow_lag_min": 45.0,
    "coast_lead_min": 90.0,
}

MAIN_SCREEN = re.compile(r"^\s*\d+\.0")

state.persist("pyscript.nibeopt_last_step", default_value="none")
state.persist("pyscript.nibeopt_written_at", default_value="none")
state.persist("pyscript.nibeopt_calibration", default_value="none")
state.persist("pyscript.nibeopt_last_notice", default_value="none")
# The slow correction to the hold: an integral of the model's own error, in steps.
# Persisted so a reload does not throw away a week of accumulated correction.
state.persist("pyscript.nibeopt_hold_bias", default_value="0")
state.persist("pyscript.nibeopt_arb_rows", default_value="[]")
state.persist("pyscript.nibeopt_arb_day", default_value="none")
state.persist("pyscript.nibeopt_arb_acc", default_value="none")

# pyscript.reload re-imports the app but leaves the previous module's time triggers
# registered, so a reload can leave two instances both running ticks. The older one
# then publishes its own idea of the world, and the newest attributes lose fields the
# older code never knew about. Every instance stamps itself on load; a tick whose
# instance is no longer the newest one does nothing.
#
# That stamp is not enough on its own, because it travels through pyscript's state
# cache, which can hand back the value it had before `state.set`. So a second,
# independent check asks the files: if either source file is newer than this load,
# this context is running code that has already been replaced, and it must neither
# publish nor write. A stale context in `act` mode would otherwise command offsets
# chosen by a planner nobody is looking at any more.
_INSTANCE = str(datetime.now(timezone.utc).timestamp())
_SOURCES = ("pyscript/nibeopt.py", "pyscript/modules/nibeopt_core.py")
# A literal, because `hass.config.path(...)` does not survive pyscript's
# attribute resolution: it raises NameError: name 'hass.config' is not
# defined, which took the whole tick down when this guard first ran.
_CONFIG_DIR = "/config"

_forecast_cache = {"at": None, "points": []}
_tick_clock = {"at": None}
# Our own last write, in memory. The persisted copy is for across a restart;
# this copy is for the ninety seconds after a write, when pyscript's state cache
# can still hand back the value from before it and the grace window looks expired.
_write_clock = {"at": None}
# Consecutive ticks on which the knob echo contradicted what we believe is set.
# One sample is not evidence -- the panel takes a few seconds to apply a write --
# so the override is only declared on the second tick in a row.
_echo_strikes = {"count": 0}
# The last compressor transition we saw, in memory: when it happened, at what price, and
# whether the pump was running for the stretch that ended there. A reload starts empty
# and so loses the stretch between the last transition and the load, which is bounded by
# one reload and never re-counts time that has already been banked.
_arb_clock = {"at": None, "price": None, "running": False}
# The ledger of stretches, read once and then held in memory. It is a list of rows,
# so it lives in a file: a Home Assistant state is capped at 255 characters, and a
# JSON ledger hits that ceiling after four rows -- the first four banks of a day, and
# then every write is refused and the window silently stops moving.
_arb_ledger = {"rows": None}
# Tank samples in memory, newest last: (epoch seconds, degrees). Only while the panel
# is actually on the hot water menu, which is roughly half the time, so the window is
# generous -- the tank cools slowly enough that a gap does not spoil a slope fit.
# The room the last plan said we would be at in fifteen minutes, and when it said it.
# The estimator compares it with what the sensor reports, so a coast, a preheat or a
# price peak is never mistaken for model error.
_predict = {"at": None, "room": None}
# A deliberate held offset, from pyscript.nibeopt_probe, and when it expires.
_probe = {"until": None, "step": None}
# The offset currently held and the room it started at, so any held offset -- planned,
# probed or turned by hand -- leaves the measurement behind that ADR-0017 asks for.
_stretch = {"offset": None, "at": None, "room": None}
_tank_samples = {"points": []}
_TANK_WINDOW_S = 4 * 3600.0
_TANK_MAX_POINTS = 400


# --------------------------------------------------------------------------
# reading
# --------------------------------------------------------------------------


def _signed(value):
    """+3 / -3 / 0 — pyscript's evaluator handles this, '+d' format specs less so."""
    return ("+" + str(value)) if value > 0 else str(value)


def _state(entity, default=None):
    """State of an entity, or `default` when it does not exist yet.

    pyscript raises NameError for an unknown entity instead of returning None,
    which turns a missing helper or a startup race into a dead app.
    """
    try:
        return state.get(entity)
    except Exception:
        return default


def _float(entity, default=None):
    raw = _state(entity)
    if raw in (None, "", "unknown", "unavailable", "none"):
        return default
    try:
        return float(raw)
    except (TypeError, ValueError):
        return default


def _age_seconds(entity):
    """Seconds since the reading was last updated, or 0.0 if it cannot be known.

    A numeric reading that has silently stopped updating is the one failure the
    value itself cannot reveal, so this prefers the entity timestamp. If pyscript
    cannot supply one, the health check falls back to what the state says, which
    still catches `unavailable` and `unknown`.
    """
    stamp = None
    try:
        domain, _, name = entity.partition(".")
        holder = globals().get(domain)
        if holder is not None:
            stamp = getattr(getattr(holder, name), "last_updated", None)
    except Exception:
        stamp = None
    if not isinstance(stamp, datetime):
        return 0.0
    if stamp.tzinfo is None:
        stamp = stamp.replace(tzinfo=timezone.utc)
    return (datetime.now(timezone.utc) - stamp.astimezone(timezone.utc)).total_seconds()


def _since_write_s():
    """Seconds since our last successful write, or effectively forever.

    Used for the echo grace window: right after a write the knob still reports the
    old placement, and that is not a foreign write.
    """
    return core.write_age_s(
        datetime.now(timezone.utc).timestamp(),
        _write_clock["at"],
        _state("pyscript.nibeopt_written_at"),
    )


def _tank_reading():
    """The hot water temperature, or None when the panel is not showing it.

    The panel is the only place it exists: the bus carries the refrigerant loop, the
    outdoor temperature and the water return, and nothing about the tank. Both the
    menu number and the bare-value test have to agree before this reports anything --
    a panel left on the flow screen must not publish a flow temperature as a tank.
    """
    return core.tank_temperature(
        _state(CONFIG["tank_row_entity"]),
        _state(CONFIG["menu_row_entity"]),
        CONFIG["tank_menu"],
    )


def _tank_remember():
    """Keep a rolling window of tank samples; return the current reading or None.

    In memory only, like the write clock: this is a fit, not a record. The window is
    four hours because the panel is only on the hot water menu about half the time and
    the tank cools at roughly a kelvin an hour, so a gap costs resolution rather than
    the answer.
    """
    value = _tank_reading()
    if value is None:
        return None
    now = datetime.now(timezone.utc).timestamp()
    points = _tank_samples["points"]
    # One sample a minute: the panel redraws about once a second and the value moves
    # by a hundredth of a degree, so storing every redraw fills the window with near
    # duplicates and the slope stops meaning anything.
    if not points or now - points[-1][0] >= CONFIG["tank_sample_s"]:
        points.append((now, value))
    else:
        points[-1] = (points[-1][0], value)
    cutoff = now - _TANK_WINDOW_S
    while points and (points[0][0] < cutoff or len(points) > _TANK_MAX_POINTS):
        points.pop(0)
    return value


def _tank_start_c():
    """The tank temperature at which the machine starts a charge.

    From the helper when the owner has set one, else the configured default. Clamped
    to a range where a decay extrapolation still means something -- a threshold at the
    bottom of the tank would forecast a charge that is never due.
    """
    value = _float(CONFIG["tank_start_entity"], CONFIG["tank_start_c"])
    if value is None:
        value = CONFIG["tank_start_c"]
    return max(20.0, min(60.0, value))


def _tank_forecast():
    """(temperature, state, hours, age_s) for the tank, using only fresh samples.

    ``state`` is ``charging``, ``due`` or ``unknown`` as the core decides. The
    temperature is None when the panel has been away long enough that the last
    reading is no longer current -- publishing yesterday evening's tank as this
    morning's measurement is the one thing this must not do.
    """
    points = _tank_samples["points"]
    if not points:
        return None, "unknown", None, None
    now = datetime.now(timezone.utc).timestamp()
    age = now - points[-1][0]
    if age > CONFIG["tank_max_age_s"]:
        return None, "unknown", None, age
    state, hours = core.dhw_forecast(
        points, _tank_start_c(), CONFIG["tank_horizon_h"]
    )
    return points[-1][1], state, hours, age


def _as_datetime(value):
    """Datetime from whatever the attribute holds: datetime, ISO string or proxy.

    pyscript wraps attribute values, so `isinstance(value, str)` is not a safe
    gate; stringify and parse instead of trusting the type.
    """
    if isinstance(value, datetime):
        moment = value
    else:
        try:
            moment = datetime.fromisoformat(str(value).replace("Z", "+00:00"))
        except ValueError:
            return None
    if moment.tzinfo is None:
        moment = moment.replace(tzinfo=timezone.utc)
    return moment.astimezone(timezone.utc)


def _quarter_floor(moment):
    moment = moment.astimezone(timezone.utc)
    return moment.replace(
        minute=(moment.minute // CONFIG["interval_min"]) * CONFIG["interval_min"],
        second=0,
        microsecond=0,
    )


def _price_points():
    try:
        attributes = state.getattr(CONFIG["price_entity"]) or {}
    except Exception:
        attributes = {}
    points = {}
    for key in ("raw_today", "raw_tomorrow", "raw"):
        try:
            entries = attributes.get(key) or []
        except Exception:
            entries = []
        for entry in entries:
            try:
                start = _as_datetime(entry.get("start"))
                value = entry.get("value")
            except Exception:
                continue
            if start is None or value is None:
                continue
            try:
                points[start] = float(value)
            except (TypeError, ValueError):
                continue
    return points


def _price_attribute_report():
    """What the price entity actually offers, for the log when parsing fails."""
    try:
        attributes = state.getattr(CONFIG["price_entity"]) or {}
        keys = list(attributes.keys())
    except Exception as error:
        return "attributes unreadable: " + str(error)
    report = "attributes " + str(keys)
    for key in ("raw_today", "raw_tomorrow", "raw"):
        try:
            entries = attributes.get(key)
        except Exception:
            entries = None
        if entries:
            try:
                first = entries[0]
                report += "; " + key + "[0]=" + str(first)
            except Exception:
                report += "; " + key + " present"
            break
    return report


def _price_series(now, intervals):
    """Prices in SEK/kWh on the interval grid, from the current interval on."""
    points = _price_points()
    start = _quarter_floor(now)
    series = []
    gaps = 0
    for k in range(intervals):
        stamp = start + timedelta(minutes=CONFIG["interval_min"] * k)
        value = points.get(stamp)
        if value is None:
            gaps += 1
            if gaps > 1 or not series:
                break
            value = series[-1]
        else:
            gaps = 0
        series.append(value)
    coverage_h = len(series) * CONFIG["interval_h"]
    return series, coverage_h


def _forecast_points():
    now = datetime.now(timezone.utc)
    cached_at = _forecast_cache["at"]
    if cached_at is not None and (now - cached_at).total_seconds() < CONFIG["forecast_cache_s"]:
        return _forecast_cache["points"]
    points = []
    try:
        try:
            response = service.call(
                "weather",
                "get_forecasts",
                entity_id=CONFIG["weather_entity"],
                type="hourly",
                return_response=True,
            )
        except TypeError:
            # older pyscript cannot ask for a service response; no forecast is tolerable
            response = service.call(
                "weather",
                "get_forecasts",
                entity_id=CONFIG["weather_entity"],
                type="hourly",
            )
        payload = (response or {}).get("response", response) or {}
        entries = (payload.get(CONFIG["weather_entity"]) or {}).get("forecast") or []
        for entry in entries:
            moment = _as_datetime(entry.get("datetime"))
            temperature = entry.get("temperature")
            if moment is None or temperature is None:
                continue
            points.append((moment, float(temperature)))
        points.sort()
    except Exception as error:
        log.debug("nibeopt: no weather forecast (%s)", error)
        points = []
    _forecast_cache["at"] = now
    _forecast_cache["points"] = points
    return points


def _outdoor_series(now, count):
    fallback = _float(CONFIG["outdoor_entity"])
    if fallback is None:
        fallback = _float(CONFIG["outdoor_fallback_entity"], 5.0)
    points = _forecast_points()
    start = _quarter_floor(now)
    series = []
    for k in range(count):
        stamp = start + timedelta(minutes=CONFIG["interval_min"] * k)
        value = None
        if points:
            if stamp <= points[0][0]:
                value = points[0][1]
            elif stamp >= points[-1][0]:
                value = points[-1][1]
            else:
                for (left_at, left), (right_at, right) in zip(points, points[1:]):
                    if left_at <= stamp <= right_at:
                        span = (right_at - left_at).total_seconds() or 1.0
                        share = (stamp - left_at).total_seconds() / span
                        value = left + (right - left) * share
                        break
        series.append(float(fallback if value is None else value))
    return series


def _mode():
    raw = _state(CONFIG["mode_entity"])
    return raw if raw in core.MODES else core.MODE_SHADOW


def _calibration():
    raw = _state("pyscript.nibeopt_calibration")
    try:
        base, readings = [float(part) for part in str(raw).split(",")[:2]]
        return base, readings
    except (TypeError, ValueError):
        return float(CONFIG["base"]), float(CONFIG["readings_per_step"])


def _actuator():
    base, readings = _calibration()
    return core.Actuator(base=base, readings_per_step=readings, step_k=CONFIG["step_k"])


def _last_step():
    raw = _state("pyscript.nibeopt_last_step")
    try:
        return int(float(raw))
    except (TypeError, ValueError):
        return None



# --------------------------------------------------------------------------
# deciding
# --------------------------------------------------------------------------


def _limits():
    """The owner's three temperatures: to hold, coldest allowed, warmest allowed.

    Read from the helpers every tick, so moving a slider applies to the next quarter
    hour without a reload. A missing or unreadable helper falls back to the configured
    default, and core.comfort_from_limits() is what holds the three in an order the
    planner can use -- a slider pair that crosses cannot take the tick down.
    """
    target = _float(CONFIG["target_entity"], CONFIG["target_c"])
    lowest = _float(CONFIG["temp_min_entity"], CONFIG["temp_min_c"])
    highest = _float(CONFIG["temp_max_entity"], CONFIG["temp_max_c"])
    if target is None:
        target = CONFIG["target_c"]
    if lowest is None:
        lowest = CONFIG["temp_min_c"]
    if highest is None:
        highest = CONFIG["temp_max_c"]
    return target, lowest, highest


def _comfort():
    """The comfort geometry as a core object, from the helpers."""
    target, lowest, highest = _limits()
    return core.comfort_from_limits(
        target,
        lowest,
        highest,
        base=core.Comfort(
            preheat_allowance=CONFIG["preheat_allowance"],
            weight_target=CONFIG["weight_target"],
        ),
    )


def _hold_bias():
    """The slow correction to the hold, in steps, as the last tick left it."""
    value = _float("pyscript.nibeopt_hold_bias", 0.0)
    return 0.0 if value is None else value


def _learn(now, room):
    """Feed the plan's own prediction error into the hold bias, slowly.

    This is the measured half of the baseline: the model says where the knob has to sit
    for the target, and this integrates what it got wrong. Comparing the room the last
    plan predicted with the room the sensor reports means a coast, a preheat or a peak
    is never read as estimator error; requiring a fresh prediction (five minutes to half
    an hour old) keeps weather, occupancy and a sleeping sensor out of it. It only learns
    in `act`, because in the other modes the knob was not doing what the plan wanted.
    """
    bias = _hold_bias()
    at = _predict["at"]
    predicted = _predict["room"]
    if at is None or predicted is None or room is None:
        return bias
    if _mode() != core.MODE_ACT:
        return bias
    age = (now - at).total_seconds()
    if age < 300.0 or age > 1800.0:
        return bias
    bias = core.hold_bias_update(
        bias,
        room - predicted,
        age / 3600.0,
        gain_steps_per_k_h=CONFIG["hold_bias_gain"],
        deadband_c=CONFIG["hold_bias_deadband_c"],
        limit_steps=CONFIG["hold_bias_limit"],
    )
    state.set("pyscript.nibeopt_hold_bias", str(round(bias, 3)))
    return bias


def _stretch_update(now, offset, room, outdoor_c):
    """Record how the house actually answers a held offset.

    The descent budget is a claim about what the machine lets a coast spend, and the
    only way to settle it is to watch one. Every held offset is recorded -- probed,
    planned or turned by hand -- so the evidence accumulates without a separate
    experiment. ``budget_k`` is the claim; ``drop_k`` is what happened.
    """
    if offset is None:
        return
    if _stretch["offset"] != offset:
        _finish_stretch(now, room, outdoor_c)
        _stretch["offset"] = offset
        _stretch["at"] = now
        _stretch["room"] = room
    at = _stretch["at"]
    start = _stretch["room"]
    hours = 0.0
    if at is not None:
        hours = (now - at).total_seconds() / 3600.0
    drop = 0.0
    if start is not None and room is not None:
        drop = start - room
    state.set(
        "pyscript.nibeopt_stretch",
        str(round(hours, 2)),
        {
            "friendly_name": "nibeopt held stretch",
            "unit_of_measurement": "h",
            "icon": "mdi:timer-sand",
            "offset": offset,
            "room_start": None if start is None else round(start, 2),
            "room_now": None if room is None else round(room, 2),
            "drop_k": round(drop, 2),
            "budget_k": CONFIG["coast_max_drop_k"],
            "outdoor_c": None if outdoor_c is None else round(outdoor_c, 1),
        },
    )


def _finish_stretch(now, room, outdoor_c):
    """Publish the stretch that just ended, before the next one starts.

    The number worth having is the one at the *end* of a held offset, and resetting in
    place threw it away: the probe that held -7 from 22:52 to 01:52 on 2026-12-12 was
    overwritten the moment the plan wrote its next offset, and the drop had to be
    recovered from the recorder's history instead. So `nibeopt_stretch` is the stretch
    running now, and `nibeopt_stretch_last` is the last one that actually completed.
    """
    at = _stretch["at"]
    start = _stretch["room"]
    offset = _stretch["offset"]
    if at is None or start is None or offset is None or room is None:
        return
    hours = (now - at).total_seconds() / 3600.0
    if hours < 0.25:
        return
    state.set(
        "pyscript.nibeopt_stretch_last",
        str(round(hours, 2)),
        {
            "friendly_name": "nibeopt last held stretch",
            "unit_of_measurement": "h",
            "icon": "mdi:history",
            "offset": offset,
            "room_start": round(start, 2),
            "room_end": round(room, 2),
            "drop_k": round(start - room, 2),
            "budget_k": CONFIG["coast_max_drop_k"],
            "outdoor_c": None if outdoor_c is None else round(outdoor_c, 1),
            "ended": now.isoformat(),
        },
    )


def _probe_step(now):
    """The offset a running probe has asked for, or None when none is running."""
    until = _probe["until"]
    if until is None:
        return None
    if now.timestamp() > until:
        log.warning("nibeopt: probe finished, handing the knob back to the plan")
        _probe["until"] = None
        _probe["step"] = None
        return None
    return _probe["step"]


def _model():
    """The plant, curve and comfort settings as core objects (cheap to build)."""
    return dict(
        curve=core.Curve(points=CONFIG["curve_points"]),
        plant=core.Plant(
            room_capacity_kwh_per_k=CONFIG["room_capacity_kwh_per_k"],
            envelope_kw_per_k=CONFIG["envelope_kw_per_k"],
            radiator_kw_per_k=CONFIG["radiator_kw_per_k"],
            radiator_exponent=CONFIG["radiator_exponent"],
            cop_carnot_fraction=CONFIG["cop_carnot_fraction"],
        ),
        comfort=_comfort(),
        config=core.PlanConfig(
            interval_h=CONFIG["interval_h"],
            horizon_h=CONFIG["horizon_h"],
            move_penalty=CONFIG["move_penalty"],
            start_penalty=CONFIG["start_penalty"],
            flow_lag_min=CONFIG["flow_lag_min"],
            coast_lead_min=CONFIG["coast_lead_min"],
            coast_max_drop_k=CONFIG["coast_max_drop_k"],
        ),
    )


def _plan_series(now, prices, outdoor, plan):
    """The plan as timestamped rows, for charts.

    A JSON string, not nested attributes: an ApexCharts data_generator parses it in
    the browser, and the recorder stays cheaper than with five parallel arrays.
    """
    rows = []
    length = len(plan.offsets)
    for k in range(length):
        moment = now + timedelta(minutes=CONFIG["interval_min"] * k)
        room = plan.room[k] if k < len(plan.room) else plan.room[-1]
        row = {
            "t": int(moment.timestamp() * 1000),
            "offset": int(plan.offsets[k]),
            "room": round(float(room), 2),
            "price": round(float(prices[k]), 3) if k < len(prices) else None,
            "outdoor": round(float(outdoor[k]), 1) if k < len(outdoor) else None,
        }
        rows.append(row)
    return json.dumps(rows)


def _publish(plan, decision, coverage_h, outdoor_ok, commanded, origin, series):
    """Publish the decision. ``commanded`` is the offset we last wrote, which is
    the durable record: the plan is a wish, the commanded offset is history."""
    # What the plan was actually priced with, after the helpers were ordered and
    # clamped: the sliders are the owner's wish, these four are the geometry that ran.
    comfort = _comfort()
    try:
        if commanded is not None:
            state.set(
                "pyscript.nibeopt_curve_offset",
                str(commanded),
                {
                    "friendly_name": "nibeopt curve offset",
                    "unit_of_measurement": "step",
                    "state_class": "measurement",
                    "icon": "mdi:tune-vertical",
                },
            )
        state.set(
            "pyscript.nibeopt_plan",
            _signed(plan.first_step),
            {
                "reason": decision.reason,
                "friendly_name": "nibeopt plan",
                "series": series,
                "series_fields": "t,offset,room,price,outdoor",
                "predicted_cost": plan.cost,
                "hold_cost": plan.hold_cost,
                "move_gain": (
                    None if plan.hold_cost is None else round(plan.hold_cost - plan.cost, 2)
                ),
                "feasible": plan.feasible,
                "min_room": plan.min_room,
                "hold_step": plan.hold_step,
                "hold_equilibrium": plan.hold_equilibrium,
                "coast_depth": plan.coast_depth,
                "hold_bias": round(_hold_bias(), 3),
                "target_c": round(comfort.target_c, 2),
                "band_low": round(comfort.band_low, 2),
                "band_high": round(comfort.band_high, 2),
                "floor": round(comfort.floor, 2),
                "price_coverage_h": round(coverage_h, 2),
                "weather_forecast": outdoor_ok,
                "notes": "; ".join(plan.notes),
                "candidates": "; ".join(
                    [_signed(step) + " at " + str(cost) for step, cost in plan.candidates]
                ),
                "origin_step": _signed(origin),
                "core_fingerprint": core.fingerprint(),
                "instance": _INSTANCE,
                "icon": "mdi:chart-timeline-variant",
            },
        )
        state.set(
            "pyscript.nibeopt_predicted_cost",
            str(round(plan.cost, 2)),
            {
                "friendly_name": "nibeopt predicted cost",
                "unit_of_measurement": "SEK",
                "icon": "mdi:cash-clock",
            },
        )
        state.set(
            "pyscript.nibeopt_holding",
            "off" if decision.write else "on",
            {
                "friendly_name": "nibeopt holding",
                "reason": decision.reason,
                "icon": "mdi:hand-back-right-outline",
            },
        )
        state.set(
            "pyscript.nibeopt_advisories",
            str(len(decision.advisories)),
            {
                "friendly_name": "nibeopt advisories",
                "messages": " | ".join(decision.advisories),
                "icon": "mdi:alert-circle-outline",
            },
        )
    except Exception as error:
        log.warning("nibeopt: could not publish state (%s)", error)


def _notify(reason, message):
    if _state("pyscript.nibeopt_last_notice") == reason:
        return
    state.set("pyscript.nibeopt_last_notice", reason)
    try:
        persistent_notification.create(
            title="nibeopt",
            message=message,
            notification_id="nibeopt",
        )
    except Exception as error:
        log.warning("nibeopt: could not notify (%s)", error)


# --------------------------------------------------------------------------
# arbitrage: what the compressor spent, and at which price
# --------------------------------------------------------------------------


def _arb_day():
    return datetime.now().date().isoformat()


def _arb_accumulator():
    """The day's accumulator, reset the first time it is touched on a new day.

    The day boundary is the local one, because that is the boundary the owner reads the
    price day on. Both halves persist as two scalars rather than one dict: pyscript's
    ``state.persist`` mirrors strings, and a packed string survives a restart without
    pyscript having to be trusted with a structure.
    """
    day = _arb_day()
    if str(_state("pyscript.nibeopt_arb_day") or "") != day:
        return day, core.Arbitrage()
    return day, core.unpack_arbitrage(_state("pyscript.nibeopt_arb_acc"))


def _arb_save(day, acc):
    try:
        state.set("pyscript.nibeopt_arb_day", day)
        state.set("pyscript.nibeopt_arb_acc", core.pack_arbitrage(acc))
    except Exception as error:
        log.warning("nibeopt: could not persist the arbitrage (%s)", error)


def _read_text(path):
    """A whole file, or None when it is not there.

    Deliberately ``os.open``/``os.read`` rather than ``open``: pyscript removes the
    ``open`` builtin (it is on its excluded-builtins list), so the builtin raises
    ``NameError`` inside what looks like ordinary Python. The ``os`` module it does hand
    over is the real one, and the descriptor API is enough for a file this size.
    """
    if os is None:
        return None
    try:
        descriptor = os.open(path, os.O_RDONLY)
    except FileNotFoundError:
        return None
    try:
        pieces = []
        while True:
            piece = os.read(descriptor, 65536)
            if not piece:
                break
            pieces.append(piece)
        return b"".join(pieces).decode()
    except Exception as error:
        log.warning("nibeopt: could not read %s (%s)", path, error)
        return None
    finally:
        os.close(descriptor)


def _write_text(path, text):
    """Replace a file in one step, so a tick cannot leave half a ledger behind."""
    if os is None:
        return False
    temporary = path + ".tmp"
    try:
        descriptor = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o644)
        try:
            os.write(descriptor, text.encode())
        finally:
            os.close(descriptor)
        os.replace(temporary, path)
        return True
    except Exception as error:
        log.warning("nibeopt: could not write %s (%s)", path, error)
        return False


def _arb_rows():
    """The last day and a bit of compressor stretches, from the ledger file.

    The day accumulator answers "how is today going" and resets at midnight; the
    dashboard wants a window that slides, and a reload must not blank it, so the
    stretches themselves are kept. One row is ``[end_epoch, price, minutes, running]``,
    which is exactly what ``core.rolling_arbitrage`` consumes.

    A file rather than a state: Home Assistant refuses a state longer than 255
    characters, which a JSON ledger reaches on its fourth row, and the failure shows up
    as one warning per tick while the window quietly freezes. Read once and cached,
    because the tick touches it every time.
    """
    if _arb_ledger["rows"] is None:
        text = _read_text(CONFIG["arb_rows_path"])
        rows = []
        if text:
            try:
                rows = json.loads(text)
            except Exception as error:
                log.warning("nibeopt: the arbitrage ledger is unreadable (%s)", error)
                rows = []
        _arb_ledger["rows"] = rows if isinstance(rows, list) else []
    return list(_arb_ledger["rows"])


def _arb_rows_save(rows, now_s):
    kept = core.prune_stretches(rows, now_s, CONFIG["arb_window_h"] + 2.0)
    _arb_ledger["rows"] = kept
    _write_text(CONFIG["arb_rows_path"], json.dumps(kept))
    return kept


def _publish_arb_rows(rows, now_s):
    """A count, not the rows: 255 characters is what a state is good for.

    ``span_h`` and ``last_end`` are the two numbers that say whether the ledger behind
    the rolling window is actually moving, which is the failure worth being able to see.
    """
    span_h = 0.0
    if rows:
        try:
            first_start = float(rows[0][0]) - float(rows[0][2]) * 60.0
            span_h = round((float(now_s) - first_start) / 3600.0, 2)
        except (TypeError, ValueError, IndexError):
            span_h = 0.0
    try:
        state.set(
            "pyscript.nibeopt_arb_rows",
            str(len(rows)),
            {
                "friendly_name": "nibeopt arbitrage ledger",
                "icon": "mdi:database-clock",
                "unit_of_measurement": "stretches",
                "span_h": span_h,
                "last_end": (int(float(rows[-1][0])) if rows else None),
                "path": CONFIG["arb_rows_path"],
            },
        )
    except Exception as error:
        log.warning("nibeopt: could not publish the arbitrage ledger (%s)", error)


def _arb_bank(now):
    """Attribute the stretch since the last bank, and keep the row for the window.

    Called from the compressor's transitions *and* from the quarter tick. The transitions
    give the exact duty cycle -- the tick alone would sample it and get a coin flip --
    while the tick keeps the clock moving and the rolling series continuous when the
    pump runs for hours without cycling.
    """
    minutes = (now - _arb_clock["at"]) / 60.0 if _arb_clock["at"] is not None else 0.0
    if minutes <= 0.0:
        return 0.0
    day, accumulator = _arb_accumulator()
    accumulator = core.attribute(
        accumulator,
        price=_arb_clock["price"],
        minutes=minutes,
        running=_arb_clock["running"],
    )
    rows = core.append_stretch(
        _arb_rows(),
        now,
        _arb_clock["price"],
        minutes,
        _arb_clock["running"],
        CONFIG["arb_window_h"] + 2.0,
    )
    kept = _arb_rows_save(rows, now)
    _publish_arb_rows(kept, now)
    _arb_save(day, accumulator)
    _arb_clock["at"] = now
    return minutes


def _series_rows(grid):
    """The core's ``[start_ms, price, run]`` triples as named rows.

    The core keeps the array shape because it is what the tests and the arithmetic want;
    a chart is happier with names, and a published attribute that says ``series_fields:
    t,price,run`` should actually carry those fields.
    """
    rows = []
    for slot in grid:
        try:
            rows.append({"t": int(slot[0]), "price": slot[1], "run": slot[2]})
        except (TypeError, ValueError, IndexError):
            continue
    return rows


def _publish_arbitrage_24h():
    """Publish the rolling window and the series the dashboard plots."""
    now = datetime.now(timezone.utc).timestamp()
    rows = _arb_rows()
    report = core.rolling_arbitrage(
        rows,
        now,
        hours=CONFIG["arb_window_h"],
        interval_min=CONFIG["interval_min"],
        electric_kw=CONFIG["electric_kw"],
    )
    attributes = {
        "friendly_name": "nibeopt arbitrage, last 24 h",
        "icon": "mdi:chart-waterfall",
        "unit_of_measurement": "SEK/kWh",
        "state_class": "measurement",
        "window_h": report["hours"],
        "clock_h": report["clock_h"],
        "run_h": report["run_h"],
        "skipped_h": report["skipped_h"],
        "mean_price": report["mean_price"],
        "runtime_price": report["runtime_price"],
        "kwh": report["kwh"],
        "saving_sek": report["saving_sek"],
        "headroom_price": report["headroom_price"],
        "headroom_sek": report["headroom_sek"],
        "note": report["note"],
        "series": json.dumps(_series_rows(report["series"])),
        "series_fields": "t,price,run",
    }
    try:
        if report["arbitrage"] is None:
            state.set("pyscript.nibeopt_arbitrage_24h", "unknown", attributes)
        else:
            state.set("pyscript.nibeopt_arbitrage_24h", str(report["arbitrage"]), attributes)
    except Exception as error:
        log.warning("nibeopt: could not publish the rolling arbitrage (%s)", error)


def _arb_seed():
    """Start the stopwatch from now, if it is not already running.

    Called from the tick as well as from the startup hook, so any reload -- and there is
    one per deploy -- resumes attribution on its first quarter hour instead of waiting
    for the compressor to cycle through off and back on.
    """
    if _arb_clock["at"] is None:
        _arb_clock["at"] = datetime.now(timezone.utc).timestamp()
        _arb_clock["price"] = _float(CONFIG["price_entity"])
        _arb_clock["running"] = _state(CONFIG["compressor_entity"]) == "on"


def _publish_arbitrage():
    """Publish the day's achieved arbitrage and the pump hours behind it."""
    day, accumulator = _arb_accumulator()
    report = core.summarise(accumulator, electric_kw=CONFIG["electric_kw"])
    attributes = {
        "friendly_name": "nibeopt arbitrage",
        "icon": "mdi:scale-balance",
        "day": day,
        "mean_price": report["mean_price"],
        "runtime_price": report["runtime_price"],
        "run_h": report["run_h"],
        "clock_h": report["clock_h"],
        "saving_sek": report["saving_sek"],
        "skipped_h": report["skipped_h"],
        "electric_kw": CONFIG["electric_kw"],
        "note": report["note"],
    }
    try:
        if report["arbitrage"] is None:
            state.set("pyscript.nibeopt_arbitrage", "unknown", attributes)
        else:
            priced = dict(attributes)
            priced["unit_of_measurement"] = "SEK/kWh"
            priced["state_class"] = "measurement"
            state.set("pyscript.nibeopt_arbitrage", str(report["arbitrage"]), priced)
        state.set(
            "pyscript.nibeopt_runtime_h",
            str(report["run_h"]),
            {
                "friendly_name": "nibeopt compressor hours today",
                "unit_of_measurement": "h",
                "state_class": "measurement",
                "icon": "mdi:timer-outline",
                "day": day,
                "clock_h": report["clock_h"],
            },
        )
    except Exception as error:
        log.warning("nibeopt: could not publish the arbitrage (%s)", error)


# --------------------------------------------------------------------------
# acting
# --------------------------------------------------------------------------


@time_trigger("startup")
def nibeopt_startup():
    state.set("pyscript.nibeopt_instance", _INSTANCE)
    log.info(
        "nibeopt: loaded as instance %s, core %s, mode is %s",
        _INSTANCE, core.fingerprint(), _mode(),
    )
    nibeopt_tick("startup")


@time_trigger("cron(0,15,30,45 * * * *)")
def nibeopt_quarter():
    nibeopt_tick("quarter")


@state_trigger(
    CONFIG["tank_row_entity"] + " or " + CONFIG["menu_row_entity"]
)
def nibeopt_on_panel(value=None, old_value=None, **kwargs):
    """The panel redraws on its own schedule; only remember, never publish.

    Publishing here would put a state change into the recorder every second the hot
    water menu is up, and the derived entities are computed once a minute anyway.
    """
    _tank_remember()


@time_trigger("cron(* * * * *)")
def nibeopt_minute():
    """Publish the tank and its forecast.

    Two entities, because they answer different questions. The temperature is a
    measurement, and it goes `unknown` the moment the panel has been away long enough
    that the last reading is not current -- a stale tank published as a fresh one is
    worse than no tank at all. The forecast is an inference and has three states:
    ``charging`` while the pump is filling the tank, a clock time when the decay
    reaches the charge point inside the horizon, and `unknown` otherwise.
    """
    _tank_remember()
    temperature, state_name, hours, age = _tank_forecast()
    menu = core.panel_menu(_state(CONFIG["menu_row_entity"]))
    points = _tank_samples["points"]
    if temperature is None:
        if not points:
            note = "no reading yet; the panel has to be on menu 1.0"
        else:
            note = "panel is elsewhere; last reading " + str(int((age or 0.0) / 60.0)) + " min ago"
        state.set(
            "pyscript.nibeopt_tank_c",
            "unknown",
            {
                "friendly_name": "nibeopt hot water",
                "icon": "mdi:water-thermometer",
                "menu": menu,
                "note": note,
                "last_c": None if not points else round(points[-1][1], 1),
            },
        )
    else:
        state.set(
            "pyscript.nibeopt_tank_c",
            str(round(temperature, 1)),
            {
                "friendly_name": "nibeopt hot water",
                "unit_of_measurement": "\u00b0C",
                "icon": "mdi:water-thermometer",
                "menu": menu,
                "age_min": round((age or 0.0) / 60.0, 1),
                "samples": len(points),
                "window_h": _TANK_WINDOW_S / 3600.0,
                "charging": state_name == "charging",
            },
        )
    if state_name == "charging":
        state.set(
            "pyscript.nibeopt_dhw_eta",
            "charging",
            {
                "friendly_name": "nibeopt hot water charge",
                "icon": "mdi:water-boiler",
                "start_c": _tank_start_c(),
                "tank_c": None if temperature is None else round(temperature, 1),
                "note": "the pump is filling the tank; the house gets nothing meanwhile",
            },
        )
    elif state_name == "due":
        due = datetime.now(timezone.utc) + timedelta(hours=hours)
        state.set(
            "pyscript.nibeopt_dhw_eta",
            due.astimezone().strftime("%H:%M"),
            {
                "friendly_name": "nibeopt hot water charge",
                "icon": "mdi:water-boiler",
                "hours": round(hours, 2),
                "start_c": _tank_start_c(),
                "samples": len(points),
                "tank_c": round(temperature, 1),
            },
        )
    else:
        state.set(
            "pyscript.nibeopt_dhw_eta",
            "unknown",
            {
                "friendly_name": "nibeopt hot water charge",
                "icon": "mdi:water-boiler",
                "start_c": _tank_start_c(),
                "tank_c": None if temperature is None else round(temperature, 1),
                "note": (
                    "no reading from the panel"
                    if temperature is None
                    else "not due inside " + str(CONFIG["tank_horizon_h"]) + " h"
                ),
            },
        )


@state_trigger(CONFIG["compressor_entity"])
def nibeopt_on_compressor(value=None, old_value=None, **kwargs):
    """Bank the stretch that just ended, then re-publish the day's trade.

    Exact durations come from the transitions rather than from sampling the binary
    sensor on the tick: the tick runs every quarter hour and the compressor cycles
    several times inside one, so a sampled duty cycle would be close to a coin flip.
    The stretch is priced at the tariff in force when it *started*; one that straddles a
    step is attributed to the earlier one, which is a few percent on a single interval
    and not a trend.
    """
    _arb_seed()
    now = datetime.now(timezone.utc).timestamp()
    _arb_bank(now)
    _arb_clock["price"] = _float(CONFIG["price_entity"])
    _arb_clock["running"] = str(value) == "on"
    _publish_arbitrage()
    _publish_arbitrage_24h()


@state_trigger(CONFIG["price_entity"])
def nibeopt_on_price(value=None, old_value=None, **kwargs):
    now = datetime.now(timezone.utc)
    last = _tick_clock["at"]
    if last is not None and (now - last).total_seconds() < CONFIG["price_trigger_throttle_s"]:
        return
    nibeopt_tick("price")


@state_trigger(CONFIG["mode_entity"])
def nibeopt_on_mode(value=None, old_value=None, **kwargs):
    """A mode change applies at once, not at the next quarter hour.

    Deliberately not throttled. `off` and `shadow` exist to stop writes, and making the
    owner wait up to fifteen minutes for the tick that reads the switch is the wrong
    trade against one extra planner run; flipping a dropdown is not a drag, so nothing
    here needs the throttle the price and temperature triggers carry.
    """
    nibeopt_tick("mode")


@state_trigger(
    CONFIG["target_entity"] + " or " + CONFIG["temp_min_entity"] + " or "
    + CONFIG["temp_max_entity"]
)
def nibeopt_on_temperatures(value=None, old_value=None, **kwargs):
    """A slider applies at the next tick, or now if one is not already running.

    Dragging a slider emits a state change per step and the planner runs inline on the
    event loop, so this reuses the price trigger's throttle: at most one replan per two
    minutes, and the quarter-hour cron still means the plan is never older than that
    whatever the throttle skips.
    """
    now = datetime.now(timezone.utc)
    last = _tick_clock["at"]
    if last is not None and (now - last).total_seconds() < CONFIG["price_trigger_throttle_s"]:
        return
    nibeopt_tick("temperatures")


@service
def nibeopt_run():
    """Manual trigger: Developer Tools -> Actions -> pyscript.nibeopt_run."""
    return nibeopt_tick("manual")


@service
def nibeopt_probe(depth=4, hours=3.0):
    """Hold ``depth`` steps below the hold for a few hours, to measure a coast.

    The one question ADR-0013 answered with a single four-hour stretch, and that
    ADR-0017 turned back into a parameter: how far does the room actually fall, and
    does the machine stop it? This writes through the same guarded script the plan
    uses, refuses unless the controller is in `act` with a fresh room reading, holds
    for at most six hours, and expires on its own. The stretch it produces is recorded
    on `pyscript.nibeopt_stretch`.
    """
    now = datetime.now(timezone.utc)
    mode = _mode()
    if mode != core.MODE_ACT:
        return {"ok": False, "reason": "mode_" + mode}
    try:
        hours = float(hours)
    except (TypeError, ValueError):
        hours = 3.0
    if hours < 0.25:
        hours = 0.25
    if hours > 6.0:
        hours = 6.0
    try:
        depth = int(depth)
    except (TypeError, ValueError):
        depth = 4
    if depth < 1:
        depth = 1
    if depth > 7:
        depth = 7
    actuator = _actuator()
    model = _model()
    outdoor = _float(CONFIG["outdoor_entity"])
    if outdoor is None:
        outdoor = 5.0
    target = _comfort().target_c
    hold = core.hold_step_estimate(
        target, outdoor, _hold_bias(), actuator, model["curve"], model["plant"]
    )
    step = actuator.clamp(hold - depth)
    _probe["step"] = step
    _probe["until"] = now.timestamp() + hours * 3600.0
    log.warning(
        "nibeopt: probe holding offset %+d for %.2f h (hold %+d, target %.1f C)",
        step, hours, hold, target,
    )
    return {"ok": True, "step": step, "hold": hold, "depth": depth, "hours": hours}


def _superseded():
    """True when another load of this app is newer than this one.

    Compares load timestamps rather than the current owner, because pyscript's
    state cache can still hold the previous value right after ``state.set``: an
    equality check made the newest instance skip its own startup tick.
    """
    owner = _state("pyscript.nibeopt_instance")
    try:
        return float(owner) > float(_INSTANCE) + 0.001
    except (TypeError, ValueError):
        return False


def _stale_code():
    """True when the files on disk are newer than the code this context loaded.

    The only check a leftover context cannot lie its way out of: it does not
    depend on pyscript's state cache, and the files are the single thing both
    contexts agree on. Failing open if `os` is unavailable keeps a working
    install working.
    """
    if os is None:
        return False
    try:
        newest = 0.0
        for name in _SOURCES:
            moment = os.path.getmtime(_CONFIG_DIR + "/" + name)
            if moment > newest:
                newest = moment
        if newest <= 0.0:
            return False
        return core.is_stale(_INSTANCE, newest)
    except Exception as error:
        # A guard that can break the tick is worse than no guard: failing open
        # leaves a working install working, and the log says why.
        log.warning("nibeopt: freshness check failed (%s), assuming current", error)
        return False


def nibeopt_tick(trigger=""):
    if _stale_code():
        log.warning(
            "nibeopt: %s tick ignored, this instance is running code older than the "
            "files on disk; reload pyscript or restart the app",
            trigger,
        )
        state.set("pyscript.nibeopt_stale", "on")
        return {"ok": False, "reason": "stale_code"}
    if _superseded():
        log.info("nibeopt: %s tick ignored, superseded instance", trigger)
        return {"ok": False, "reason": "superseded"}
    state.set("pyscript.nibeopt_stale", "off")
    now = datetime.now(timezone.utc)
    _tick_clock["at"] = now
    # Before anything that can hold: the arbitrage is a measurement, and it has to keep
    # being published on a tick that has no plan to make.
    _arb_seed()
    _arb_bank(now.timestamp())
    _arb_clock["price"] = _float(CONFIG["price_entity"])
    _arb_clock["running"] = _state(CONFIG["compressor_entity"]) == "on"
    _publish_arbitrage()
    _publish_arbitrage_24h()
    intervals = int(round(CONFIG["horizon_h"] / CONFIG["interval_h"]))

    room = _float(CONFIG["room_entity"])
    prices, coverage_h = _price_series(now, intervals)
    outdoor_ok = bool(_forecast_points())
    mode = _mode()
    actuator = _actuator()
    last_step = _last_step()

    if room is None or not prices:
        reason = "no_room_data" if room is None else "no_prices"
        log.warning("nibeopt: holding (%s)", reason)
        if reason == "no_prices":
            log.warning("nibeopt: price parsing found nothing in %s", _price_attribute_report())
        try:
            state.set(
                "pyscript.nibeopt_holding",
                "on",
                {"friendly_name": "nibeopt holding", "reason": reason},
            )
        except Exception:
            pass
        return {"ok": False, "reason": reason}

    outdoor = _outdoor_series(now, len(prices))
    # Called inline, not through task.executor: pyscript wraps imported module
    # functions, and its executor rejects anything that is not a plain Python
    # function, so the wrapped planner is refused. The price is about 3 s of the
    # event loop once per quarter hour, measured; every call inside the interval
    # loop has to be cheap by construction, see docs/adr/0004.
    # The measured half of the baseline, learned before the plan is made: the plan is
    # what the bias corrects, so the bias it is correcting has to be this tick's.
    bias = _learn(now, room)
    origin = core.origin_step(actuator, last_step, _state(CONFIG["knob_entity"]))
    plan = core.make_plan(
        room_c=room,
        prices=prices,
        outdoor=outdoor,
        current_step=origin,
        actuator=actuator,
        hold_bias_steps=bias,
        **_model(),
    )

    health = core.Health(
        mode=mode,
        emulating=_state(CONFIG["emulation_switch"]) == "on",
        display_polled=_state(CONFIG["polled_entity"]) == "on",
        main_screen=bool(MAIN_SCREEN.match(str(_state(CONFIG["screen_row_entity"]) or ""))),
        room_age_s=_age_seconds(CONFIG["room_entity"]),
        price_coverage_h=coverage_h,
        observed_reading=_float(CONFIG["knob_entity"]),
        last_step=last_step,
        since_write_s=_since_write_s(),
    )
    disagrees = core.echo_disagrees(
        actuator,
        last_step,
        health.observed_reading,
        health.since_write_s,
        core.PolicyConfig(max_room_age_s=CONFIG["max_room_age_s"],
                          min_price_coverage_h=CONFIG["min_price_coverage_h"]).echo_grace_s,
    )
    _echo_strikes["count"] = _echo_strikes["count"] + 1 if disagrees else 0
    health = core.Health(
        mode=health.mode,
        emulating=health.emulating,
        display_polled=health.display_polled,
        main_screen=health.main_screen,
        room_age_s=health.room_age_s,
        price_coverage_h=health.price_coverage_h,
        observed_reading=health.observed_reading,
        last_step=health.last_step,
        since_write_s=health.since_write_s,
        override_strikes=_echo_strikes["count"],
    )
    decision = core.decide(
        plan=plan,
        health=health,
        actuator=actuator,
        config=core.PolicyConfig(
            max_room_age_s=CONFIG["max_room_age_s"],
            min_price_coverage_h=CONFIG["min_price_coverage_h"],
            min_dwell_s=CONFIG["min_dwell_min"] * 60.0,
            min_move_gain_sek=CONFIG["min_move_gain_sek"],
        ),
    )

    # What this plan says the room will be in fifteen minutes: the estimator's next
    # comparison, and the only honest way to tell model error from a coast.
    _predict["at"] = now
    _predict["room"] = plan.room[1] if len(plan.room) > 1 else None

    advisories = list(decision.advisories)
    if not outdoor_ok:
        advisories.append("no weather forecast: using the current outdoor temperature")

    # A running probe outranks the plan: it exists to hold one offset long enough to
    # measure what the house does with it.
    probe_step = _probe_step(now)
    probe = core.probe_decision(probe_step, mode, last_step)
    if probe_step is not None and probe is None:
        # The mode outranks the probe. Left running, a probe would write for its
        # remaining hours in `shadow`, which is the one promise that mode makes.
        log.warning(
            "nibeopt: probe holding %s dropped, mode is %s", _signed(probe_step), mode
        )
        _probe["until"] = None
        _probe["step"] = None
    if probe is not None:
        advisories.append(
            "probe: holding offset " + _signed(probe_step) + " for the measurement"
        )
        decision = core.probe_decision(probe_step, mode, last_step, advisories)

    wrote = None
    if decision.write:
        try:
            # Through service.call, not script.<name>(...): pyscript resolves a
            # literal domain.service call at compile time, but a getattr on the
            # "script" namespace fails at runtime with "name 'script' is not
            # defined". Same shape as the forecast call above.
            service.call("script", CONFIG["write_script"], curve_step=decision.step)
        except Exception as error:
            log.error("nibeopt: write rejected (%s)", error)
            advisories.append(
                "write of offset " + _signed(decision.step) + " rejected: " + str(error)
                + " (does the curve script have the curve_step field?)"
            )
            decision = core.Decision(
                write=False,
                step=decision.step,
                reason="write_rejected",
                advisories=tuple(advisories),
                demote=decision.demote,
            )
        else:
            written_now = datetime.now(timezone.utc).timestamp()
            _write_clock["at"] = written_now
            state.set("pyscript.nibeopt_last_step", str(decision.step))
            state.set("pyscript.nibeopt_written_at", str(written_now))
            wrote = decision.step
            log.info(
                "nibeopt: wrote offset %+d (was %s) cost %.2f SEK min room %.1f C",
                decision.step,
                last_step,
                plan.cost,
                plan.min_room,
            )

    commanded = wrote if wrote is not None else last_step
    _stretch_update(now, commanded, room, _float(CONFIG["outdoor_entity"]))
    _publish(
        plan, decision, coverage_h, outdoor_ok, commanded, origin,
        _plan_series(now, prices, outdoor, plan),
    )

    if wrote is not None:
        return {"ok": True, "wrote": wrote, "reason": "write"}

    log.info(
        "nibeopt: %s (plan %+d, cost %.2f SEK, min room %.1f C)",
        decision.reason,
        plan.first_step,
        plan.cost,
        plan.min_room,
    )

    if decision.demote and mode == core.MODE_ACT:
        try:
            input_select.select_option(entity_id=CONFIG["mode_entity"], option=core.MODE_SHADOW)
        except Exception as error:
            log.warning("nibeopt: could not demote to shadow (%s)", error)

    for advisory in advisories:
        _notify(advisory, advisory)

    return {"ok": True, "wrote": None, "reason": decision.reason, "plan": plan.first_step}

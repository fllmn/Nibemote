"""vvm300-calibrate — one-off measurement of the knob's reading-to-offset mapping.

Human-run pyscript app. It is **not** part of the control loop and ``nibeopt.py``
never imports it. It presses display keys, which nothing else in this project
does, because reading the curve offset back is the only way to learn the base and
the readings-per-step that every write depends on.

What it does, per encoder reading ``p``:

1. writes ``p`` to the knob number (an absolute encoder reading, 0-255),
2. waits for the panel to redraw,
3. reads the row that shows the curve offset and parses the integer,
4. fits ``reading = base + offset * readings_per_step`` by least squares.

The fitted pair is published as ``pyscript.nibeopt_calibration`` in the
``base,readings_per_step`` form ``nibeopt.py`` reads, and logged as a table for
the record. Nothing is written back to the pump's settings.

Usage from Developer Tools -> Actions::

    action: pyscript.vvm300_calibrate
    data:
      nav: "plus,plus,enter"         # optional: reach the curve-offset screen
      readings: "13,64,128,192,242"   # spread them: base and counts-per-step
                                     # are correlated when every sample sits
                                     # near the middle
      offset_entity: sensor.nibe_vvm300_display_row_2

Guards: refuses unless the display emulator is armed and polled, and unless
``input_select.nibeopt_mode`` is ``off``, so no controller write can land in the
middle of a measurement.
"""

import re
from datetime import datetime, timedelta, timezone

import nibeopt_core as core

CONFIG = {
    "mode_entity": "input_select.nibeopt_mode",
    "emulation_switch": "switch.nibe_vvm300_enable_display_emulation",
    "polled_entity": "binary_sensor.nibe_vvm300_display_polled",
    "knob_entity": "number.nibe_vvm300_display_knob",
    "key_buttons": {
        "plus": "button.nibe_vvm300_display_plus",
        "minus": "button.nibe_vvm300_display_minus",
        "enter": "button.nibe_vvm300_display_enter",
    },
}

INTEGER = re.compile(r"[-+]?\d+")


def _press(keys):
    for key in [part.strip() for part in (keys or "").split(",") if part.strip()]:
        entity = CONFIG["key_buttons"].get(key)
        if entity is None:
            raise ValueError("unknown key " + repr(key) + "; use plus, minus or enter")
        button.press(entity_id=entity)
        task.sleep(0.6)


def _state(entity, default=None):
    """State of an entity, or `default` when pyscript does not know it."""
    try:
        return state.get(entity)
    except Exception:
        return default


def _signed(value):
    return ("+" + str(value)) if value > 0 else str(value)


def _parse_offset(text):
    match = INTEGER.search(str(text or ""))
    return int(match.group()) if match else None


def _guards():
    problems = []
    if _state(CONFIG["mode_entity"]) != "off":
        problems.append(CONFIG["mode_entity"] + " must be off")
    if _state(CONFIG["emulation_switch"]) != "on":
        problems.append("display emulation must be armed")
    if _state(CONFIG["polled_entity"]) != "on":
        problems.append("the display must be polled by the pump")
    return problems


@service("vvm300_calibrate")
def vvm300_calibrate(
    nav: str = "",
    readings: str = "13,64,128,192,242",
    offset_entity: str = "sensor.nibe_vvm300_display_row_2",
):
    problems = _guards()
    if problems:
        message = "calibration refused: " + "; ".join(problems)
        log.error("vvm300-calibrate: %s", message)
        return {"ok": False, "reason": message}

    try:
        wanted = [int(part) for part in str(readings).split(",") if part.strip()]
    except ValueError:
        return {"ok": False, "reason": "readings must be integers: " + repr(readings)}
    if len(wanted) < 2:
        return {"ok": False, "reason": "at least two readings are needed"}

    log.warning(
        "vvm300-calibrate: starting on %s; the pump's offset will move for about %d s",
        offset_entity,
        len(wanted) * 4,
    )
    if nav:
        log.info("vvm300-calibrate: pressing %s to reach the curve offset screen", nav)
        _press(nav)

    samples = []
    table = []
    for reading in wanted:
        number.set_value(entity_id=CONFIG["knob_entity"], value=reading)
        task.sleep(3.0)
        shown = _state(offset_entity)
        offset = _parse_offset(shown)
        if offset is None:
            table.append("reading " + str(reading) + " -> could not read an offset from " + repr(shown))
            continue
        samples.append((reading, offset))
        table.append("reading " + str(reading) + " -> offset " + _signed(offset) + "   (row reads " + repr(shown) + ")")

    for line in table:
        log.info("vvm300-calibrate: %s", line)

    if len({offset for _, offset in samples}) < 2:
        message = (
            "the offset did not change across readings; the screen is probably not the "
            "curve offset, or the writes did not land. Samples: "
            + "; ".join(table)
        )
        log.error("vvm300-calibrate: %s", message)
        return {"ok": False, "reason": message}

    fit = core.fit_calibration(samples)
    actuator = fit.actuator()
    state.set(
        "pyscript.nibeopt_calibration",
        str(fit.base) + "," + str(fit.readings_per_step),
        {
            "friendly_name": "nibeopt calibration",
            "samples": "; ".join([str(reading) + "->" + _signed(offset) for reading, offset in samples]),
            "residuals": ",".join([str(value) for value in fit.residuals]),
            "reachable": str(actuator.min_step()) + ".." + str(actuator.max_step()),
            "measured_at": datetime.now(timezone.utc).isoformat(timespec="minutes"),
        },
    )
    # Keep the script's base and the planner's base in step: if they disagree,
    # every write looks like a foreign write to nibeopt's override detection.
    try:
        input_number.set_value(entity_id="input_number.vvm300_knob_base", value=round(fit.base))
        log.info("vvm300-calibrate: input_number.vvm300_knob_base set to %.0f", round(fit.base))
    except Exception as error:
        log.warning(
            "vvm300-calibrate: could not set input_number.vvm300_knob_base (%s); "
            "set it to %.2f by hand so the script and the planner agree",
            error,
            fit.base,
        )

    log.warning(
        "vvm300-calibrate: note that interior samples only bound the fit to half a "
        "step; the readings at the very ends of 0-255 are the ones that pin it"
    )
    log.warning(
        "vvm300-calibrate: base %.2f, %.3f readings per step, reachable %d..%d, residuals %s",
        fit.base,
        fit.readings_per_step,
        actuator.min_step(),
        actuator.max_step(),
        fit.residuals,
    )
    return {
        "ok": True,
        "base": fit.base,
        "readings_per_step": fit.readings_per_step,
        "min_step": actuator.min_step(),
        "max_step": actuator.max_step(),
        "samples": samples,
    }

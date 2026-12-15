"""nibeopt core: quantiser, plant model, planner and hold policy.

Pure Python, no Home Assistant and no nibemote imports, so the whole decision
path runs in a plain interpreter and is covered by pytest. The pyscript app
(``pyscript/nibeopt.py``) is the only code that touches entities.

Units
-----
curve offset    integer steps, positive = warmer curve (the control variable)
step            1.9 K of flow setpoint; the VVM300's own quantisation
encoder reading 0-255, 12.75 readings per step; not an offset
temperature     degrees C for room, outdoor and flow
energy          kWh, thermal unless the name says electric
power           kW
money           SEK

The planner solves a shortest path with a **hard** comfort floor: transitions
that would take the predicted room below the floor are removed. If no path
survives, the floor is re-solved as a steep price so a plan still exists, and
that plan is marked infeasible — which is what stops it being written.
"""

from __future__ import annotations

import math
import re
from dataclasses import dataclass
from typing import List, Optional, Sequence, Tuple

# Measured on the machine, 2026-12-01, by walking menu 2.2 and reading the flow
# setpoint on menu 2.0: readings 0/77/84/119/126/133/255 showed offsets
# -10/-4/-3/-1/0/0/+10, and 4 steps of offset moved the setpoint 30.1 -> 37.7 C.
# Bumped when the planner's *behaviour* changes without a default changing, so the
# published fingerprint can tell a reloaded context from a stale one. The defaults
# alone were not enough: the cost model changed twice without any of them moving.
CORE_REV = "2026-12-13c"

STEP_K = 1.9
READINGS_PER_STEP = 12.75
DEFAULT_BASE = 128.0
STEP_LIMIT = 10
READING_MIN = 0.0
READING_MAX = 255.0


# --------------------------------------------------------------------------
# actuator: the knob and its reachable range
# --------------------------------------------------------------------------


@dataclass(frozen=True)
class Actuator:
    """The front-panel knob: an absolute encoder the VVM300 quantises to steps.

    ``base`` is the reading that means offset 0; ``readings_per_step`` is how
    many readings make one step. Both come from the calibration run. With the
    defaults (base 133, 14 readings per step) the reachable range is -9..+8,
    which is narrower and more upward-biased than the VVM300's -10..+10.
    """

    base: float = DEFAULT_BASE
    readings_per_step: float = READINGS_PER_STEP
    step_k: float = STEP_K

    def placement(self, step: int) -> int:
        """Encoder reading for an offset, saturated at what the encoder reaches."""
        reading = int(round(self.base + step * self.readings_per_step))
        return int(max(READING_MIN, min(READING_MAX, reading)))

    def step_for_reading(self, reading: float) -> int:
        """What the pump shows for a reading: round((reading - base) / per step)."""
        return int(round((float(reading) - self.base) / self.readings_per_step))

    def reachable(self, step: int) -> bool:
        """True when this offset's placement reads back as this offset.

        A round trip, not a range check: a request past the encoder's end still
        lands on it, so saturation has to be part of the answer. With base 128
        the accepted range is the pump's whole -10..+10, which is why base 128
        is the number to calibrate for.
        """
        return self.step_for_reading(self.placement(step)) == step

    def steps(self) -> Tuple[int, ...]:
        return tuple([step for step in range(-STEP_LIMIT, STEP_LIMIT + 1) if self.reachable(step)])

    def min_step(self) -> int:
        """Coldest expressible offset. A method, not a property: pyscript's AST
        evaluator hands back the getter object instead of calling it."""
        return self.steps()[0]

    def max_step(self) -> int:
        """Warmest expressible offset. A method, not a property, see min_step."""
        return self.steps()[-1]

    def reading(self, step: int) -> int:
        if not self.reachable(step):
            raise ValueError("offset " + str(step) + " cannot be expressed on this encoder")
        return self.placement(step)

    def flow_shift(self, step: int) -> float:
        """Flow-setpoint shift in K produced by an offset."""
        return step * self.step_k

    def clamp(self, step: float) -> int:
        wanted = max(-STEP_LIMIT, min(STEP_LIMIT, int(round(step))))
        best = self.steps()[0]
        for candidate in self.steps():
            if abs(candidate - wanted) < abs(best - wanted):
                best = candidate
        return best


@dataclass(frozen=True)
class Calibration:
    """Result of the one-off reading-to-offset measurement."""

    base: float
    readings_per_step: float
    residuals: Tuple[float, ...] = ()

    def actuator(self, step_k: float = STEP_K) -> Actuator:
        return Actuator(base=self.base, readings_per_step=self.readings_per_step, step_k=step_k)


def fit_calibration(samples: Sequence[Tuple[float, float]]) -> Calibration:
    """Least-squares fit of encoder reading against displayed curve offset.

    ``samples`` are ``(reading, offset)`` pairs read off the VVM300's curve
    screen. At least two distinct offsets are needed; the slope is the readings
    per step and the intercept is the base.
    """
    points = [(float(offset), float(reading)) for reading, offset in samples]
    if len(points) < 2:
        raise ValueError("need at least two calibration samples")
    if len({offset for offset, _ in points}) < 2:
        raise ValueError("calibration samples must cover two distinct offsets")
    n = len(points)
    sum_x = sum([x for x, _ in points])
    sum_y = sum([y for _, y in points])
    sum_xx = sum([x * x for x, _ in points])
    sum_xy = sum([x * y for x, y in points])
    denominator = n * sum_xx - sum_x * sum_x
    if denominator == 0:
        raise ValueError("calibration samples are degenerate")
    slope = (n * sum_xy - sum_x * sum_y) / denominator
    intercept = (sum_y - slope * sum_x) / n

    # The pump rounds, so least squares lands between the real values and the
    # problem is under-determined: several (base, per step) pairs reproduce every
    # sample. Search absolute grids -- not offsets from the fit, or the true pair
    # is never a candidate: coarse first, then fine around the winner. Among the
    # geometries that reproduce every sample, prefer the smallest worst error,
    # which is what the pump's rounding bounds at half a count.
    def score(base: float, per_step: float):
        if per_step == 0:
            return None
        errors = [y - (base + x * per_step) for x, y in points]
        mismatches = 0
        for x, y in points:
            if round((y - base) / per_step) != x:
                mismatches += 1
        worst = 0.0
        total = 0.0
        for error in errors:
            if abs(error) > worst:
                worst = abs(error)
            total += error * error
        return (mismatches, worst, total), errors

    def lattice(centre: float, span: float, resolution: float):
        """Multiples of `resolution` within `span` of `centre`.

        A lattice, not an offset from the estimate: the true geometry is very
        likely a whole count or a round fraction, and an offset grid anchored on
        the least-squares answer never lands on it.
        """
        low = int(math.ceil((centre - span) / resolution))
        high = int(math.floor((centre + span) / resolution))
        return [index * resolution for index in range(low, high + 1)]

    best = None
    for base in lattice(intercept, 4.0, 0.05):
        for per_step in lattice(slope, 1.0, 0.05):
            scored = score(base, per_step)
            if scored is not None and (best is None or scored[0] < best[0]):
                best = (scored[0], base, per_step, scored[1])
    if best is not None:
        _, coarse_base, coarse_step, _ = best
        for base in lattice(coarse_base, 0.1, 0.005):
            for per_step in lattice(coarse_step, 0.1, 0.005):
                scored = score(base, per_step)
                if scored is not None and scored[0] < best[0]:
                    best = (scored[0], base, per_step, scored[1])
    _, base, per_step, errors = best
    return Calibration(
        base=round(base, 3),
        readings_per_step=round(per_step, 4),
        residuals=tuple([round(error, 2) for error in errors]),
    )


# --------------------------------------------------------------------------
# heating curve and plant
# --------------------------------------------------------------------------


@dataclass(frozen=True)
class Curve:
    """The heating curve as a lookup: outdoor temperature -> flow setpoint.

    Anchored on the machine: at 4.1 C outdoor and offset 0 the panel showed a
    37.7 C flow setpoint (menu 2.0), and this table gives 37.5 C there. The rest
    of the shape is a plausible middle curve; replace the points as more of the
    curve is measured. Values outside the table are extrapolated from the end
    segments and clipped to a sane flow range.
    """

    points: Tuple[Tuple[float, float], ...] = (
        (20.0, 27.0),
        (15.0, 31.0),
        (10.0, 34.0),
        (5.0, 37.0),
        (0.0, 40.0),
        (-5.0, 43.5),
        (-10.0, 47.0),
        (-15.0, 51.0),
        (-20.0, 55.0),
    )

    def flow(self, outdoor_c: float) -> float:
        points = list(self.points)
        points.sort()
        if outdoor_c <= points[0][0]:
            (x0, y0), (x1, y1) = points[0], points[1]
        elif outdoor_c >= points[-1][0]:
            (x0, y0), (x1, y1) = points[-2], points[-1]
        else:
            (x0, y0), (x1, y1) = points[0], points[1]
            for lower, upper in zip(points, points[1:]):
                if lower[0] <= outdoor_c <= upper[0]:
                    (x0, y0), (x1, y1) = lower, upper
                    break
        flow = y0 + (y1 - y0) * (outdoor_c - x0) / (x1 - x0)
        return min(80.0, max(15.0, flow))


@dataclass(frozen=True)
class Plant:
    """1R1C house plus a radiator law and a Carnot-style COP.

    Hand-set for v0 and meant to be refitted from recorded history. The radiator
    coefficient is anchored on the measurement: 37.7 C of flow holds about 21 C
    at 4.1 C outdoor, which this model reproduces as 21.8 C. One step is worth
    about 1.1 K of steady-state room temperature there.
    """

    # Refitted 2026-12-01 against four days of recorder history (room, outdoor and
    # the knob), scoring night hours only because a south-facing living room's
    # afternoons are solar gain rather than heating. Capacity and envelope are a
    # ridge -- every increase in C can be matched by one in UA -- so the fit does
    # not pin C down; what it does say is which side of 6 kWh/K the truth is on:
    # RMSE 0.49 K at 6 (tau 26 h), 0.43 K at 10 (43 h), 0.34 K at 20 (87 h), with
    # the room's own night-to-night spread at 0.46 K. 10 kWh/K is inside the
    # preferred region without being its extreme, and tau now sits above the 24 h
    # horizon, which is the state the owner described from the house.
    room_capacity_kwh_per_k: float = 10.0
    # The sag is gone. It was never a property of the house: it was the VVM300's own
    # controller showing up as a clamp, measured once (2026-12-04, a -4 held for 4 h 45
    # while the room gave 0.7 K and stopped) and then written down as 7 kWh of storage.
    # Two things were wrong with that. Measured as energy it silently moved whenever the
    # thermal capacity was refitted; and anchored on the curve's equilibrium it sat
    # *above* the room in cold weather, where held_kw() handed every offset from -3 down
    # the curve's own output -- so the model claimed a deeper coast heats the house more
    # (see docs/adr/0017-the-hold-is-the-anchor.md).
    #
    # What replaces it is a policy, not a plant property: PlanConfig.coast_max_drop_k,
    # kelvin below the hold's own equilibrium that a coast may spend. The plant keeps
    # only the physics.
    # Refitted 2026-12-01 from the machine: with the knob on offset 0 and 4.6-5.5 C
    # outdoor the living room sat at 21.6-21.9 C, where 0.25 predicts 21.0. At 0.23
    # the model gives 21.59, which matches. One step is worth about 1.1 K of
    # steady-state room temperature here, not the 2.5 K this docstring used to claim.
    envelope_kw_per_k: float = 0.23
    radiator_kw_per_k: float = 0.109
    radiator_exponent: float = 1.3
    cop_carnot_fraction: float = 0.42
    cop_min: float = 1.5
    cop_max: float = 6.0

    def heat_kw(self, flow_c: float, room_c: float) -> float:
        drive = flow_c - room_c
        if drive <= 0.0:
            return 0.0
        return self.radiator_kw_per_k * drive ** self.radiator_exponent

    def equilibrium_room(self, flow_c: float, outdoor_c: float) -> float:
        """Room temperature this flow rate holds: radiator output = envelope loss.

        Bisection over a bracketed interval, because the radiator law has an
        exponent and there is no closed form. Forty steps is exact to a
        thousandth of a kelvin and costs nothing next to a simulation.

        This is the question the planner has to ask about the offset it *leaves
        behind*: an offset whose equilibrium sits below the band is not a coast,
        it is a slow setback, and the room only fails to arrive there because the
        horizon ran out first.
        """
        low = float(outdoor_c) - 5.0
        high = float(flow_c) + 5.0
        for _ in range(40):
            middle = 0.5 * (low + high)
            excess = self.heat_kw(flow_c, middle) - self.envelope_kw_per_k * (middle - outdoor_c)
            if excess > 0.0:
                low = middle
            else:
                high = middle
        return 0.5 * (low + high)

    def cop(self, flow_c: float, outdoor_c: float) -> float:
        lift = flow_c - outdoor_c
        if lift <= 1.0:
            return self.cop_max
        value = self.cop_carnot_fraction * (flow_c + 273.15) / lift
        return min(self.cop_max, max(self.cop_min, value))

    def next_room(self, room_c: float, outdoor_c: float, flow_c: float, interval_h: float) -> float:
        net_kw = self.heat_kw(flow_c, room_c) - self.envelope_kw_per_k * (room_c - outdoor_c)
        return room_c + net_kw * interval_h / self.room_capacity_kwh_per_k

    def held_kw(
        self,
        flow_c: float,
        room_c: float,
        outdoor_c: float,
        curve_flow_c: float,
        coast_floor_c: float,
        interval_h: float = 0.25,
    ) -> float:
        """Heat delivered this interval, with the machine defending ``coast_floor_c``.

        A commanded setback is a request, not a delivery: the VVM300 runs its own curve
        and its own gradminuter, and while the room is falling it ramps the compressor to
        stop it. So a coast spends the room down to ``coast_floor_c`` and no further;
        past that floor the interval is held at the envelope loss and paid for at that
        interval's price. That is what makes the hour a coast lands on a decision rather
        than a detail.

        The floor is the planner's descent budget below the hold (``PlanConfig``), not a
        property of the plant, and it is the only place the machine's push-back is
        modelled. Where compensation is *not* established -- a deep offset, a cold
        outdoor temperature -- the honest model is the radiator law alone, and the
        probe service is how that gets settled rather than assumed.

        The machine can only hold what the curve could deliver. On a cold enough day
        that is less than the loss, so the room keeps falling and no floor invents the
        difference -- a cold snap is not a coast.
        """
        heat = self.heat_kw(flow_c, room_c)
        loss = self.envelope_kw_per_k * (room_c - outdoor_c)
        if heat >= loss:
            return heat
        available = self.heat_kw(curve_flow_c, room_c)
        if available <= heat:
            return heat
        # Enough heat to land on the floor this interval and no further: the room
        # approaches the floor, it does not step through it. Delivering the whole loss
        # on the interval the floor is crossed overshot by an interval's worth of glide
        # and made the floor itself depend on the interval width.
        floor_kw = loss - (room_c - coast_floor_c) * self.room_capacity_kwh_per_k / interval_h
        if floor_kw > available:
            floor_kw = available
        return floor_kw if floor_kw > heat else heat

    def steady_room_gain_per_step(
        self, actuator: Actuator, curve: Curve, outdoor_c: float, room_c: float = 21.0
    ) -> float:
        """Steady-state room-temperature change per curve-offset step."""
        flow = curve.flow(outdoor_c)
        return (self.heat_kw(flow + actuator.flow_shift(1), room_c) - self.heat_kw(flow, room_c)) / self.envelope_kw_per_k


# --------------------------------------------------------------------------
# the panel's own rows: the only window onto hot water and gradminuter
# --------------------------------------------------------------------------

# Menu numbers read off the panel on 2026-11-30 by walking it and pairing row 4
# against rows 2 and 3. The number is the only stable thing on the screen: the
# title on row 3 is localised and changes with the menu type (Normal / Utokad /
# Service), and a service menu carries items the others do not.
#
#   1.0   hot water temperature          "  49.7C"      (no setpoint)
#   2.0   flow temperature               " 34.6(38.4)C" (actual and setpoint)
#   2.1   curve slope                    "     9"
#   2.2   curve offset                   "    -4"        <- the knob
#   2.3   min flow temperature           "    15C"
#   2.4   max flow temperature           "    55C"
#   2.5   outdoor compensation           "     0"
#   2.6.x own curve                      a submenu
#   2.7   return temperature             "  22.1C"
#   2.8   gradminuter                    "   -20"
#   2.9   (duplicate of 2.0 in the walk)
PANEL_MENU_HOT_WATER = "1.0"
PANEL_MENU_FLOW = "2.0"


def panel_menu(row4: object) -> str:
    """The menu number the panel is showing, from row 4's leading token.

    Row 4 is ``<menu> <clock>`` -- ``'1.0            18:45'``. Keying on the
    number rather than the title on row 3 is what makes this survive a menu-type
    change: the number stays 1.0 for hot water, the heading does not have to.
    """
    text = str(row4 or "").strip()
    match = re.match(r"^(\d+(?:\.\d+)*)\b", text)
    return match.group(1) if match else ""


def panel_value(row2: object) -> Optional[float]:
    """A single temperature reading off row 2, or None.

    Row 2 carries a bare ``'  49.7C'`` on some menus and an actual-and-setpoint
    pair ``' 34.6(38.4)C'`` on the flow screen. Only the bare form is a reading;
    treating a ``(`` pair as one would silently publish a setpoint as a
    measurement, so the parenthesis disqualifies it.
    """
    text = str(row2 or "").strip()
    if not text or "(" in text or ")" in text:
        return None
    match = re.match(r"^(-?\d+(?:\.\d+)?)", text)
    if not match:
        return None
    return float(match.group(1))


def tank_temperature(row2: object, row4: object, menu: str = PANEL_MENU_HOT_WATER) -> Optional[float]:
    """Hot water temperature, but only when the panel is actually on that menu.

    Both checks are needed and they are independent: the menu number says which
    screen it is, and the bare-value test says the line really is a reading. A
    panel left on the flow screen must not publish a flow temperature as a tank.
    """
    if panel_menu(row4) != menu:
        return None
    return panel_value(row2)


def tank_slope_c_per_h(samples: Sequence[Tuple[float, float]]) -> Optional[float]:
    """Least-squares slope of the tank against time, in C per hour.

    ``samples`` are ``(seconds, degrees)``. Returns None when there is too little
    to say: fewer than three points, or less than twenty minutes of them. The
    tank cools slowly enough (about 0.15 C/min when nobody is drawing) that a
    panel which is only on the hot water menu half the time still fits.
    """
    points = [(float(t), float(v)) for t, v in samples]
    if len(points) < 3:
        return None
    first = points[0][0]
    last = points[-1][0]
    span = last - first
    if span < 1200.0:
        return None
    # Loops, not generator expressions: pyscript's own interpreter has no
    # generators, and tests/test_pyscript_subset.py fails the build on them.
    total_t = 0.0
    total_v = 0.0
    for t, v in points:
        total_t += t
        total_v += v
    mean_t = total_t / len(points)
    mean_v = total_v / len(points)
    cov = 0.0
    var = 0.0
    for t, v in points:
        dt_ = t - mean_t
        cov += dt_ * (v - mean_v)
        var += dt_ * dt_
    if var <= 0.0:
        return None
    return cov / var * 3600.0


def tank_is_charging(
    samples: Sequence[Tuple[float, float]],
    min_rate_c_per_h: float = 0.5,
) -> bool:
    """True while the pump is filling the tank.

    A rising tank is the one thing worth saying out loud: it means the compressor is
    running for hot water, the house is getting nothing, and the price is already
    being paid. Measured 2026-12-04, a charge climbs about 40 K/h, so half a kelvin an
    hour separates it from a warm afternoon.
    """
    slope = tank_slope_c_per_h(samples)
    return slope is not None and slope > min_rate_c_per_h


def dhw_forecast(
    samples: Sequence[Tuple[float, float]],
    start_c: float,
    max_horizon_h: float = 6.0,
    charging_rate_c_per_h: float = 0.5,
) -> Tuple[str, Optional[float]]:
    """``('charging' | 'due' | 'unknown', hours)`` for the hot water tank.

    The forward-looking part is a decay extrapolation, and it stops being worth
    anything once the horizon is long enough that somebody will have had a shower
    first: a tank at 52 C cooling at 0.45 K/h is mathematically due in 26 hours, and
    that number is a lie dressed as a forecast. Six hours is inside a day's use and
    long enough to cover an evening peak.
    """
    if tank_is_charging(samples, charging_rate_c_per_h):
        return "charging", 0.0
    hours = hours_to_charge(samples, start_c)
    if hours is None:
        return "unknown", None
    if hours > max_horizon_h:
        return "unknown", None
    return "due", hours


def hours_to_charge(
    samples: Sequence[Tuple[float, float]],
    start_c: float,
    min_rate_c_per_h: float = 0.3,
) -> Optional[float]:
    """Hours until the tank falls to the temperature that starts a charge.

    The machine charges at about 40 C and stops somewhere short of 55 C
    (measured 2026-12-04: started at 39.9, stopped at 52.8, interrupted by a
    draw). What decides *when* the next charge happens is the draw, which is not
    observable, so the honest forecast is the decay extrapolated to the start
    point -- useful for hours, not days, and only while nobody is drawing.

    Returns None when the tank is not falling slowly enough to extrapolate,
    including while a charge is in progress.
    """
    slope = tank_slope_c_per_h(samples)
    if slope is None:
        return None
    if slope > -min_rate_c_per_h:
        return None
    current = float(samples[-1][1])
    if current <= start_c:
        return 0.0
    return (current - start_c) / (-slope)


# --------------------------------------------------------------------------
# comfort
# --------------------------------------------------------------------------


@dataclass(frozen=True)
class Comfort:
    """Band, floor and preheat allowance.

    ``weight_band`` is deliberately larger than the marginal energy value of a
    kelvin (about 1.7 SEK per K per hour at 0 C outdoor and 1 SEK/kWh): a
    planner that only matches it drifts to the bottom of the band and spends the
    model's error as comfort. ``weight_floor`` only matters in the infeasible
    fallback, where the floor is priced because it cannot be constrained.
    """

    band_low: float = 20.5
    band_high: float = 22.5
    floor: float = 20.0
    preheat_allowance: float = 1.0
    # Has to match the longest preheat lead, or the +1 K allowance stops applying
    # half way through the preheat the search is generating and the band's charge eats
    # the trade it was trying to make.
    preheat_lookahead_h: float = 8.0
    preheat_price_percentile: float = 80.0
    weight_floor: float = 1000.0
    weight_band: float = 5.0
    # The temperature to hold in normal operation. Without it the band's interior is
    # free, so the cheapest plan is always "as cold as the band allows" — a ratchet
    # that walks the knob down one step a day. This is the price of a kelvin below
    # the target, outside an expensive stretch; it is what makes a coast a decision
    # rather than a default.
    target_c: float = 21.5
    weight_target: float = 1.0

    def upper_limit(self, preheat: bool) -> float:
        return self.band_high + (self.preheat_allowance if preheat else 0.0)

    def cost(
        self,
        room_c: float,
        upper_limit: float,
        lower_limit: Optional[float] = None,
        charge_target: Optional[bool] = None,
    ) -> float:
        """Comfort penalty in SEK per hour at a given room temperature.

        ``lower_limit`` is the band's lower edge in normal operation and the floor
        during a coast: coasting is supposed to dip below the band there, and only
        the floor is absolute. Passing None means the band edge.

        ``charge_target`` is a separate question from where the room may go, and it
        had to be separated: whether an interval is allowed to dip below the band
        (a coast) is not the same as whether being below the target is free. Leaving
        it as None keeps the older coupling -- a coast is not charged -- which is
        what a deep coast through a price peak wants. A mild tilt wants the opposite:
        it may dip, and it still pays for the kelvins, or a flat price day turns into
        a permanent setback.
        """
        if lower_limit is None:
            lower_limit = self.band_low
        if room_c < self.floor:
            return self.weight_floor * (self.floor - room_c)
        if room_c > upper_limit:
            return self.weight_band * (room_c - upper_limit)
        if room_c < lower_limit:
            return self.weight_band * (lower_limit - room_c)
        if charge_target is None:
            charge_target = lower_limit > self.floor + 1e-9
        if room_c < self.target_c and charge_target:
            return self.weight_target * (self.target_c - room_c)
        return 0.0


# The three numbers below arrive from sliders, so they can disagree: a minimum above
# the target, a target under the floor, a maximum under the minimum. None of those is
# a house the planner can hold, and a config crash during a heating season is a worse
# outcome than a clamped target. The absolute bounds are what a typo cannot escape; the
# margin is the narrowest band left between the target and either edge.
LIMIT_MIN_C = 14.0
LIMIT_MAX_C = 26.0
LIMIT_MARGIN_C = 0.5


def comfort_from_limits(
    target_c: float,
    min_c: float,
    max_c: float,
    base: Optional[Comfort] = None,
) -> Comfort:
    """The comfort geometry that three numbers off a slider imply.

    ``min_c`` is the coldest the house may get -- the floor a coast may reach --
    and ``max_c`` the warmest it may get before the preheat allowance is added on
    top. ``target_c`` is the temperature to hold in between.

    The band's lower edge, the one that governs normal operation, is derived as the
    midpoint between the floor and the target rather than asked for separately: on
    this house 19.5 / 21.5 / 22.5 is exactly the 20.5 the code used to hard-code, so
    the shape stays the measured one and moving the target moves all of it.

    Ordering and bounds are enforced rather than assumed. The floor and ceiling are
    clamped into ``LIMIT_MIN_C``..``LIMIT_MAX_C``, the ceiling is pushed up if the
    two cross, and the target is kept at least ``LIMIT_MARGIN_C`` inside both edges.
    What comes back is always a geometry the planner can work with; what it is not
    is a report that the sliders disagreed.
    """
    limits = base or Comfort()
    low = float(min_c)
    high = float(max_c)
    target = float(target_c)
    if low < LIMIT_MIN_C:
        low = LIMIT_MIN_C
    if low > LIMIT_MAX_C - 2.0 * LIMIT_MARGIN_C:
        low = LIMIT_MAX_C - 2.0 * LIMIT_MARGIN_C
    if high > LIMIT_MAX_C:
        high = LIMIT_MAX_C
    if high < LIMIT_MIN_C + 2.0 * LIMIT_MARGIN_C:
        high = LIMIT_MIN_C + 2.0 * LIMIT_MARGIN_C
    if high < low + 2.0 * LIMIT_MARGIN_C:
        high = low + 2.0 * LIMIT_MARGIN_C
    if target < low + LIMIT_MARGIN_C:
        target = low + LIMIT_MARGIN_C
    if target > high - LIMIT_MARGIN_C:
        target = high - LIMIT_MARGIN_C
    return Comfort(
        band_low=(low + target) / 2.0,
        band_high=high,
        floor=low,
        preheat_allowance=limits.preheat_allowance,
        preheat_lookahead_h=limits.preheat_lookahead_h,
        preheat_price_percentile=limits.preheat_price_percentile,
        weight_floor=limits.weight_floor,
        weight_band=limits.weight_band,
        target_c=target,
        weight_target=limits.weight_target,
    )


# --------------------------------------------------------------------------
# planner
# --------------------------------------------------------------------------


# --------------------------------------------------------------------------
# hold: the offset that holds the house, and the slow correction to it
# --------------------------------------------------------------------------


def hold_step_model(
    target_c: float,
    outdoor_c: float,
    actuator: Optional[Actuator] = None,
    curve: Optional[Curve] = None,
    plant: Optional[Plant] = None,
) -> int:
    """The reachable offset whose equilibrium holds ``target_c`` at ``outdoor_c``.

    The feedforward half of the baseline: where the knob has to sit for the house to
    sit where the owner asked, given this curve and this plant. It is the centre the
    search draws its shapes around -- before ADR-0017 every shape was drawn around
    offset 0, which is the pump's own curve and has nothing to do with where the house
    ends up, so on any day the curve did not hold the house the shapes described the
    wrong house and a flat setback won by default.

    ``equilibrium_room`` is monotone in flow, so this bisects over the reachable
    offsets. Ties go to the warmer step: a house half a step too warm is a smaller
    problem than one half a step too cold.
    """
    actuator = actuator or Actuator()
    curve = curve or Curve()
    plant = plant or Plant()
    steps = actuator.steps()
    flow = curve.flow(outdoor_c)
    low = 0
    high = len(steps) - 1
    while low < high:
        middle = (low + high + 1) // 2
        settled = plant.equilibrium_room(flow + actuator.flow_shift(steps[middle]), outdoor_c)
        if settled <= target_c:
            low = middle
        else:
            high = middle - 1
    best = steps[low]
    if low + 1 < len(steps):
        warmer = steps[low + 1]
        error = abs(plant.equilibrium_room(flow + actuator.flow_shift(warmer), outdoor_c) - target_c)
        best_error = abs(plant.equilibrium_room(flow + actuator.flow_shift(best), outdoor_c) - target_c)
        if error < best_error:
            best = warmer
    return best


def hold_bias_update(
    bias_steps: float,
    error_c: Optional[float],
    hours: float,
    gain_steps_per_k_h: float = 0.04,
    deadband_c: float = 0.15,
    limit_steps: float = 3.0,
) -> float:
    """Integrate the model's own error into a slow correction to the hold.

    This is the measured half of the baseline. The model's equilibrium ran 0.7-0.9 K
    cold at 1-3 C outdoor (2026-12-04) and then the room sensor moved position, which
    made the band's units and the model's units disagree; a slow integral of what the
    plan predicted against what the room did corrects both without a refit and without
    fighting the pump, because it moves in steps over days, not in kelvin over a tick.

    ``error_c`` is actual minus predicted room for an interval the plan had already
    priced, so a coast, a preheat or a peak does not look like estimator error. The
    deadband is the room sensor's own resolution; the limit keeps a stuck sensor or a
    week of open windows from walking the knob away.
    """
    value = float(bias_steps)
    if error_c is None:
        return value
    error = float(error_c)
    if error > deadband_c:
        error = error - deadband_c
    elif error < -deadband_c:
        error = error + deadband_c
    else:
        return value
    value = value + float(gain_steps_per_k_h) * error * float(hours)
    if value > limit_steps:
        value = limit_steps
    if value < -limit_steps:
        value = -limit_steps
    return value


def hold_step_estimate(
    target_c: float,
    outdoor_c: float,
    bias_steps: float = 0.0,
    actuator: Optional[Actuator] = None,
    curve: Optional[Curve] = None,
    plant: Optional[Plant] = None,
) -> int:
    """The model's hold plus the slow measured correction, clamped to reachable."""
    actuator = actuator or Actuator()
    step = hold_step_model(target_c, outdoor_c, actuator, curve, plant)
    return int(actuator.clamp(step + int(round(float(bias_steps)))))


@dataclass(frozen=True)
class PlanConfig:
    """Bounds for the candidate search, all of them relative to the hold.

    The search is deliberately small: pyscript evaluates this module through its own
    AST interpreter, so every loop iteration costs orders of magnitude more than under
    CPython. The candidate count times the horizon is the whole budget.
    """

    interval_h: float = 0.25
    horizon_h: float = 24.0
    # Price of a *write*, in SEK -- not of a step. The knob is one absolute encoder
    # placement on the panel menu, so a six-step jump and a one-step nudge cost the
    # same: a charge that scales with distance was pricing a mechanism the machine
    # does not have. What a write does buy is the risk of being wrong, so it stays
    # charged; see ADR-0019.
    move_penalty: float = 1.0
    # How long the machine takes to move to a new flow setpoint, in minutes. The knob
    # does not command the compressor, it commands the *curve* the machine's own
    # controller reads: lower the offset and the setpoint it aims at moves at once, but
    # the heat it delivers follows over tens of minutes while its gradminuter integral
    # pays itself off. Modelled as a first-order lag on the applied offset, because the
    # one thing this must get right is that a coast commanded when the price rises
    # saves nothing during the first part of the block. See ADR-0020.
    flow_lag_min: float = 45.0
    # How far ahead of an expensive stretch the coast is allowed to start, in minutes.
    # The saving shows up one lag after the write, so starting at the block's first
    # expensive interval means that interval is bought at hold prices. With the lead the
    # coast is commanded during the cheap hour before it, which is the whole point.
    coast_lead_min: float = 90.0
    # How far past the end of an expensive stretch the coast is kept, in minutes. The
    # mirror of the lead: the heat commanded when the coast ends arrives one lag later,
    # so returning exactly at the last expensive interval asks the machine to work
    # during the first cheap-again intervals that are still dear. Measured 2026-12-15:
    # 1.67 h of runtime above 5.0 SEK/kWh, most of it in the hour after the block.
    coast_trail_min: float = 0.0
    # Price of a *direction reversal*, in SEK, charged on top of the write. Every coast
    # is a round trip -- down into the cheap block, back up after it -- and on this
    # machine the flow setpoint coming back up is what asks the compressor to start
    # again. Measured over six days: the pump starts 16-30 times a day on its own
    # hysteresis while the controller writes 2-9 times, so this is a charge on the
    # shape of the policy, not a model of the compressor. It is deliberately small:
    # at 2.0 SEK it vetoes coasting altogether.
    start_penalty: float = 0.5
    # How far below the hold's own equilibrium a coast may take the predicted room
    # before the machine is assumed to win the argument and hold it. This replaced a
    # 7 kWh "sag" that was one measurement (a -4 held for 4 h 45) wearing two hats --
    # storage and the pump's push-back -- and that, anchored on the curve, claimed a
    # deeper coast heats the house more (ADR-0017).
    #
    # 2.0 K is deliberately modest: it is the budget at which the 2026-12-04 stretch
    # is still explained (0.7 K of give, plus the 2-3 h it took to give it), and it is
    # the number the probe service exists to move.
    coast_max_drop_k: float = 3.0
    # The depths the search may try, in steps below the hold. Seven steps is 13.3 K of
    # flow: at 0 C outdoor that is 26.7 C, near the bottom of the curve the pump is set
    # up for, and at 10 C outdoor below it. The menu is not the limit -- the descent
    # budget and the floor are -- and a deep rung costs one simulation per lead.
    coast_depths: Tuple[int, ...] = (1, 2, 3, 4, 5, 6, 7)
    # A cold snap is not a coast: below this outdoor temperature no candidate is
    # allowed deeper than ``coast_depth_cold``, because the first thing a deep setback
    # does on a cold night is take the house somewhere one horizon cannot bring it back
    # from.
    coast_min_outdoor_c: float = -8.0
    coast_depth_cold: int = 2
    # How far ahead a preheat is aimed. The allowance in ``Comfort`` has to match the
    # longest lead, or it expires half way through the preheat it generated.
    preheat_leads_h: Tuple[float, ...] = (4.0, 8.0)
    # Steps above the hold to preheat with. 0 is in the menu because "answer this peak
    # by not coasting into it" is a real answer and, on a mild day, the right one.
    preheat_steps: Tuple[int, ...] = (0, 2)
    # Constant schedules, as offsets from the hold: what a shaped plan has to beat.
    # The two ends are in the list so the fallback still has somewhere to go when the
    # plan is infeasible and the policy asks for the warmest reachable offset.
    ladder_steps: Tuple[int, ...] = (-10, -6, -4, -2, -1, 0, 1, 2, 4, 10)
    # Cheap gaps this short inside an expensive stretch are treated as expensive, so
    # the schedule does not toggle across them; each toggle costs the move penalty
    # and saves less than that over a single interval.
    merge_gap_intervals: int = 4
    # Prices are thresholded after a moving average this many intervals wide. Without
    # it the mask toggles on every 15-minute wobble around the threshold and the knob
    # flaps between two offsets all morning.
    smooth_intervals: int = 12
    # The shallow tier marks the morning ramp. Since ADR-0015 it deflects nothing --
    # six days of `act` measured 52% compressor duty on -1 against the same 52% on 0 --
    # so it only relaxes the band and keeps the target charge.
    moderate_quantile: float = 40.0


@dataclass(frozen=True)
class Plan:
    offsets: Tuple[int, ...]
    room: Tuple[float, ...]
    cost: float
    feasible: bool
    min_room: float
    first_step: int
    notes: Tuple[str, ...] = ()
    # Best feasible candidates as (first offset, cost), cheapest first. Published
    # so a flat plan can be told apart from a search that never discriminates.
    candidates: Tuple[Tuple[int, float], ...] = ()
    # Coldest room outside a coast, which is what the comfort band is judged on.
    min_room_normal: float = 0.0
    # Room temperature the schedule's last offset would settle at if it were kept.
    # The band tier requires this to be inside the band, so a plan cannot buy a
    # cheap horizon by leaving the knob somewhere the house cannot live.
    tail_equilibrium: float = 0.0
    # What holding the current offset for the whole horizon would cost, priced with
    # the same machinery as every candidate. ``hold_cost - cost`` is therefore the
    # plan's own claim about what this write is worth, in SEK, which is what the
    # policy's anti-flap gate compares against a floor.
    hold_cost: Optional[float] = None
    # The baseline the shapes were drawn around: the offset that holds the target at
    # the horizon's mean outdoor temperature, model plus the slow measured correction.
    # Published so the plan can be read as "hold here, then deviate for the peak".
    hold_step: int = 0
    # Where that baseline settles the room, at that mean outdoor temperature.
    hold_equilibrium: float = 0.0
    # Deepest coast the search was allowed to try on this horizon, in steps below the
    # hold: zero when the outdoor interlock capped it.
    coast_depth: int = 0


def _percentile(values: Sequence[float], pct: float) -> float:
    data = []
    for value in values:
        data.append(value)
    data.sort()
    if not data:
        return float("-inf")
    if len(data) == 1:
        return data[0]
    rank = (len(data) - 1) * max(0.0, min(100.0, pct)) / 100.0
    low = int(math.floor(rank))
    high = int(math.ceil(rank))
    if low == high:
        return data[low]
    return data[low] + (data[high] - data[low]) * (rank - low)


def _smoothed(prices, width):
    """Moving average wide enough to stop a 15-minute wobble toggling the mask."""
    length = len(prices)
    half = max(0, int(width) // 2)
    out = []
    for k in range(length):
        low = k - half
        high = k + half
        if low < 0:
            low = 0
        if high > length - 1:
            high = length - 1
        total = 0.0
        for j in range(low, high + 1):
            total += prices[j]
        out.append(total / (high - low + 1))
    return out


def _expensive_mask(prices, threshold, config):
    """Which intervals count as an expensive stretch.

    Cheap gaps shorter than ``merge_gap_intervals`` are absorbed: a spike with a
    quiet half hour inside it should produce one coast, not two moves.
    """
    length = len(prices)
    mask = []
    for k in range(length):
        mask.append(1 if prices[k] > threshold else 0)
    gap = int(config.merge_gap_intervals)
    k = 0
    while k < length:
        if mask[k] == 0:
            start = k
            while k < length and mask[k] == 0:
                k += 1
            if start > 0 and k < length and (k - start) <= gap:
                for m in range(start, k):
                    mask[m] = 1
        else:
            k += 1
    return mask


def _schedules(prices, expensive_mask, moderate_mask, actuator, config, hold, max_depth):
    """Candidate offset schedules, all of them drawn around the hold.

    Three families:

    * constants around the hold -- what a shaped plan has to beat;
    * a preheat/coast pair per (lead, depth, preheat): coast ``depth`` steps below the
      hold while the price is deep, preheat ``pre`` steps above it for the lead before
      such a stretch, hold otherwise;
    * the graded shape: coast ``depth`` below the hold where the price is deep, hold
      the baseline where it is merely moderate or cheap.

    The centre is the whole point. Before ADR-0017 every shape was drawn around offset
    0 -- the pump's own curve -- so on any day the curve did not hold the house, the
    non-peak intervals of every shaped candidate were themselves out of band and the
    flat setback won by default.

    ``max_depth`` is what the outdoor interlock and the descent budget allow on this
    horizon; the depth menu in ``PlanConfig`` is the ceiling, not the answer.

    A shape's first interval is its own offset, clamped only to what the knob can
    physically reach. There used to be a per-tick move limit (two steps) on top of
    that, which made the plan's own answer unreachable: a coast that starts in two
    hours is commanded by the tick that starts it, and with the limit that tick could
    only walk toward the rung -- three writes to arrive, each one charged, and the
    first quarter of the block spent at the wrong offset. See ADR-0018.
    """
    length = len(prices)

    # clamp() rebuilds the reachable set every call and curve.flow() rebuilds and
    # sorts its table every call. Both are schedule-independent, and under
    # pyscript's interpreter calling them per interval cost ~30 s per run, so the
    # distinct offsets are resolved once and the flow series priced once.
    depths = []
    for depth in config.coast_depths:
        if depth <= max_depth:
            depths.append(depth)
    wanted = [hold]
    for offset in config.ladder_steps:
        wanted.append(hold + offset)
    for depth in depths:
        wanted.append(hold - depth)
    for preheat in config.preheat_steps:
        wanted.append(hold + preheat)
    clamped = {}
    for step in wanted:
        clamped[step] = actuator.clamp(step)
    base = clamped[hold]

    schedules = []
    for offset in config.ladder_steps:
        schedule = [clamped[hold + offset]] * length
        schedules.append(schedule)

    for lead_h in config.preheat_leads_h:
        lead = max(1, int(round(lead_h / config.interval_h)))
        for depth in depths:
            coast = clamped[hold - depth]
            for preheat in config.preheat_steps:
                warm = clamped[hold + preheat]
                schedule = []
                for k in range(length):
                    if expensive_mask[k]:
                        schedule.append(coast)
                    else:
                        hot_ahead = False
                        for j in range(k, min(length, k + lead)):
                            if expensive_mask[j]:
                                hot_ahead = True
                                break
                        if hot_ahead:
                            schedule.append(warm)
                        else:
                            schedule.append(base)
                schedules.append(schedule)

    for depth in depths:
        coast = clamped[hold - depth]
        schedule = []
        for k in range(length):
            if expensive_mask[k]:
                schedule.append(coast)
            else:
                schedule.append(base)
        schedules.append(schedule)

    # The families overlap: a preheat pair with nothing to preheat *is* the graded
    # shape, and clamping to the reachable range turns offsets the knob cannot reach
    # into the same schedule. The count is published ("chosen from N candidates"), so
    # it has to be the distinct menu, not the loops that built it.
    distinct = []
    seen = set()
    for schedule in schedules:
        key = tuple(schedule)
        if key in seen:
            continue
        seen.add(key)
        distinct.append(schedule)
    return distinct


def _band_equilibrium(
    schedule, normal_mask, worst_index, flow_curve, outdoor, curve_equilibrium, actuator, plant
):
    """Coldest equilibrium the schedule would settle at where the band applies.

    The band says where the house may *live*, and with a thermal time constant
    longer than the horizon the room is still travelling when the horizon ends.
    Judging the band on that transient made deep coasts unreachable: a plan that
    coasted correctly and had not finished recovering read as living below the
    band, so it lost to a plan that sat one step cold all day and never recovered
    either. The band is judged on the equilibrium instead, which does not depend
    on where the horizon happens to end: offset 0 is the curve, and a colder
    offset there is a setback however slowly it arrives.

    Only the intervals where the band applies count; a coast may settle anywhere
    above the floor, which is what the floor tier checks.

    One evaluation, not one per interval: an equilibrium falls with a colder offset
    and with a lower curve flow, so pairing the coldest offset the plan uses with
    ``worst_index`` -- the band interval whose curve holds the coldest equilibrium --
    bounds every interval. It is exact for every shape the search generates (the
    constant ladder is uniform, the graded and preheat shapes hold offset 0 where
    the band applies) and conservative when it is not, which is the right direction
    for a comfort check. The alternative cost ten seconds per tick under pyscript.
    """
    if worst_index is None:
        return float("inf")
    coldest_step = 0
    seen = False
    for k in range(len(schedule)):
        if not normal_mask[k]:
            continue
        if not seen or schedule[k] < coldest_step:
            coldest_step = schedule[k]
            seen = True
    if coldest_step == 0:
        return curve_equilibrium[worst_index]
    return plant.equilibrium_room(
        flow_curve[worst_index] + actuator.flow_shift(coldest_step), outdoor[worst_index]
    )


def lagged_shift(config, previous_shift, step, actuator):
    """The flow-setpoint shift actually delivered, one interval after commanding.

    First-order advance toward ``step``'s shift: the machine's setpoint walk, not a
    dead time, because the controller starts moving the moment the curve moves and then
    takes tens of minutes to arrive. ``previous_shift`` is in kelvin of flow.
    """
    target = actuator.flow_shift(step)
    lag = config.flow_lag_min / 60.0
    if lag <= 0.0:
        return target
    share = config.interval_h / lag
    if share > 1.0:
        share = 1.0
    return previous_shift + (target - previous_shift) * share


def coast_mask_for(expensive_mask, config):
    """The expensive mask, extended by the lead and the trail.

    A coast has to be commanded before the price it is avoiding arrives: the first
    intervals of an expensive block are bought at hold prices whatever the plan does,
    so the only way to spend the block at the low offset is to be there already
    (``coast_lead_min``). And it has to be *kept* past the block's end by about the
    same lag, because the heat commanded when the coast ends arrives late -- returning
    on the last expensive interval leaves the machine working through the first
    intervals that are still dear (``coast_trail_min``).
    """
    lead = int(round(config.coast_lead_min / (config.interval_h * 60.0)))
    trail = int(round(config.coast_trail_min / (config.interval_h * 60.0)))
    if lead <= 0 and trail <= 0:
        return list(expensive_mask)
    length = len(expensive_mask)
    mask = []
    for k in range(length):
        low = k - trail
        if low < 0:
            low = 0
        high = k + lead
        if high > length - 1:
            high = length - 1
        hot = 0
        for j in range(low, high + 1):
            if expensive_mask[j]:
                hot = 1
                break
        mask.append(hot)
    return mask


def movement_cost(config, previous, prev_direction, step):
    """What changing the offset to ``step`` costs, and the new direction.

    A write costs the same whatever the distance, because the machine is sent one
    absolute placement: the 2026-12 measurements say a 6-step write and a 1-step
    write are the same panel interaction. Reversing direction costs an extra start
    fee -- a coast is down and back up, and coming back up is what asks the
    compressor to start again. Repeating the offset that is already on the knob is
    free, which is what keeps a plan from being charged for standing still.
    """
    if previous is None or step == previous:
        return 0.0, prev_direction
    charge = config.move_penalty
    if prev_direction and (step - previous) * prev_direction < 0:
        charge += config.start_penalty
    direction = 1 if step > previous else -1
    return charge, direction


def _simulate(
    schedule, room_c, prices, outdoor, upper_limits, lower_limits, normal_mask,
    target_mask, actuator, flow_curve, plant, comfort, config, current_step,
    coast_floors=None,
):
    """Run one schedule through the plant; return the room trace, cost, minimums.

    ``flow_curve`` is the offset-free flow setpoint per interval, priced once for
    all candidates because it does not depend on the schedule. Two minimums come
    back: over every interval, and over the intervals that are not a coast. The
    second is what the comfort band is judged on, so a coast may dip below the band
    while it lasts without that counting as living there.

    ``target_mask`` is 0 where being below the target is free and 1 where it is
    charged; see ``Comfort.cost``. It is deliberately not the same mask as
    ``normal_mask``: a mild tilt may dip and still costs.

    ``current_step`` is where the knob actually is, and the first interval pays to
    leave it. Without that the plan could move the knob for nothing, so a price
    wobble worth a hundredth of a krona flipped the first offset and the pump was
    written twice an hour -- while every move *inside* the schedule was charged.
    It also gives the schedule the hysteresis it needs to sit still.

    ``coast_floors`` is the room each interval is not allowed to fall below before the
    machine is assumed to stop the coast: the hold's equilibrium less the descent
    budget, per interval because the hold follows the outdoor temperature. Passing None
    prices a plan against the radiator law alone, with no compensation at all, which is
    what the probe service is measuring.
    """
    interval = config.interval_h
    room = float(room_c)
    total = 0.0
    rooms = [room]
    min_room = room
    min_room_normal = room
    previous = current_step
    prev_direction = 0
    applied_shift = actuator.flow_shift(current_step)
    for k in range(len(schedule)):
        step = schedule[k]
        applied_shift = lagged_shift(config, applied_shift, step, actuator)
        flow = flow_curve[k] + applied_shift
        if coast_floors is None:
            # No compensation assumed: the radiator law alone.
            heat = plant.heat_kw(flow, room)
            running_flow = flow
        else:
            heat = plant.held_kw(flow, room, outdoor[k], flow_curve[k], coast_floors[k], interval)
            # A held interval is the pump running the curve, not the offset, so it pays
            # the curve's COP. Charging the offset's COP instead made the hold look
            # cheaper than it is, which is the wrong direction for a mechanism whose
            # whole purpose is to make an overspent coast expensive.
            running_flow = flow if heat == plant.heat_kw(flow, room) else flow_curve[k]
        total += prices[k] * heat * interval / plant.cop(running_flow, outdoor[k])
        charge, direction = movement_cost(config, previous, prev_direction, step)
        total += charge
        prev_direction = direction
        room = room + (
            heat - plant.envelope_kw_per_k * (room - outdoor[k])
        ) * interval / plant.room_capacity_kwh_per_k
        total += comfort.cost(
            room, upper_limits[k], lower_limits[k], target_mask[k] != 0
        ) * interval
        rooms.append(room)
        if room < min_room:
            min_room = room
        if normal_mask[k] and room < min_room_normal:
            min_room_normal = room
        previous = step
    return rooms, total, min_room, min_room_normal


def make_plan(
    *,
    room_c: float,
    prices: Sequence[float],
    outdoor: Sequence[float],
    current_step: int,
    actuator: Optional[Actuator] = None,
    curve: Optional[Curve] = None,
    plant: Optional[Plant] = None,
    comfort: Optional[Comfort] = None,
    config: Optional[PlanConfig] = None,
    hold_bias_steps: float = 0.0,
) -> Plan:
    """Pick the cheapest feasible schedule from a bounded candidate set.

    Same contract as ever: only ``first_step`` is written, and it is the shape's own
    offset for now -- as far from where the knob sits as the shape says, because the
    plan is recomputed every quarter hour and a coast that waits for the knob to catch
    up is a coast that starts late (ADR-0018). The difference from a dynamic program is
    that the plan is one of a few dozen shapes rather than the optimum over all 21^N
    paths; that is the price of running inside pyscript.
    """
    actuator = actuator or Actuator()
    curve = curve or Curve()
    plant = plant or Plant()
    comfort = comfort or Comfort()
    config = config or PlanConfig()

    length = min(
        len(prices), len(outdoor), max(1, int(round(config.horizon_h / config.interval_h)))
    )
    if length <= 0:
        raise ValueError("empty price or outdoor series")
    prices = [float(value) for value in prices[:length]]
    outdoor = [float(value) for value in outdoor[:length]]

    smoothed = _smoothed(prices, config.smooth_intervals)
    threshold = _percentile(smoothed, comfort.preheat_price_percentile)
    lookahead = max(1, int(round(comfort.preheat_lookahead_h / config.interval_h)))
    upper_limits = []
    for k in range(length):
        preheat = False
        for j in range(k, min(length, k + lookahead)):
            if smoothed[j] > threshold:
                preheat = True
                break
        upper_limits.append(comfort.upper_limit(preheat))

    current = actuator.clamp(current_step)
    flow_curve = [curve.flow(value) for value in outdoor]
    # During an expensive stretch the permitted range widens to the floor, so a
    # coast may dip below the band; outside one the band edge holds. Without this
    # the only way to get a deeper deflection was to lower the band for the whole
    # day, which the planner answered with a permanent setback instead of a coast.
    expensive_mask = coast_mask_for(_expensive_mask(smoothed, threshold, config), config)
    moderate_threshold = _percentile(smoothed, config.moderate_quantile)
    moderate_mask = _expensive_mask(smoothed, moderate_threshold, config)
    lower_limits = []
    normal_mask = []
    target_mask = []
    for k in range(length):
        # A mild tilt is a coast for the band's purposes -- it is allowed to dip --
        # but not for the target's: it pays for the kelvins it gives up. Suspending
        # both together is what let a flat price day turn into a permanent one-step
        # setback once the thermal mass was raised, because the room never sank far
        # enough inside the horizon to be charged for it.
        if expensive_mask[k]:
            lower_limits.append(comfort.floor)
            normal_mask.append(0)
            target_mask.append(0)
        elif moderate_mask[k]:
            lower_limits.append(comfort.floor)
            normal_mask.append(0)
            target_mask.append(1)
        else:
            lower_limits.append(comfort.band_low)
            normal_mask.append(1)
            target_mask.append(1)
    # The equilibrium the curve holds in each interval, which is what a plan that
    # sits on offset 0 is choosing. Priced once for every candidate: at an offset
    # other than 0 the equilibrium is only needed where the band applies, and the
    # graded shapes put 0 there.
    curve_equilibrium = [plant.equilibrium_room(flow_curve[k], outdoor[k]) for k in range(length)]
    # Where the knob has to sit for the house to sit on the target, and where that
    # hold settles the room. This is the baseline the shapes are drawn around; before
    # ADR-0017 they were drawn around offset 0, which is the pump's curve and says
    # nothing about where the house ends up.
    total_outdoor = 0.0
    for k in range(length):
        total_outdoor = total_outdoor + outdoor[k]
    mean_outdoor = total_outdoor / length
    hold = hold_step_estimate(
        comfort.target_c, mean_outdoor, hold_bias_steps, actuator, curve, plant
    )
    hold_equilibrium = []
    for k in range(length):
        hold_equilibrium.append(
            plant.equilibrium_room(flow_curve[k] + actuator.flow_shift(hold), outdoor[k])
        )
    # The descent budget: how far below the hold's own equilibrium a coast may take the
    # room before the machine is assumed to stop it. Per interval, because the hold
    # follows the outdoor temperature.
    drop = float(config.coast_max_drop_k)
    if drop < 0.0:
        drop = 0.0
    coast_floors = [hold_equilibrium[k] - drop for k in range(length)]
    # The interlock: a cold snap is not a coast. Depth is capped, not the budget, so a
    # cold horizon still gets a shallow coast rather than the flat setback again.
    max_depth = 0
    for depth in config.coast_depths:
        if depth > max_depth:
            max_depth = depth
    if max_depth > 0:
        for k in range(length):
            if expensive_mask[k] and outdoor[k] < config.coast_min_outdoor_c:
                if max_depth > int(config.coast_depth_cold):
                    max_depth = int(config.coast_depth_cold)
                break
    worst_normal = None
    for k in range(length):
        if not normal_mask[k]:
            continue
        if worst_normal is None or curve_equilibrium[k] < curve_equilibrium[worst_normal]:
            worst_normal = k
    schedules = _schedules(
        prices, expensive_mask, moderate_mask, actuator, config, hold, max_depth
    )

    # What staying put costs, priced exactly like a candidate so the difference is a
    # like-for-like number. This is the only honest answer to "is this write worth
    # making?": a plan that beats the price curve by a hundredth of a krona per hour
    # loses to its own move penalty, and the six-day measurement of the knob's history
    # says those were most of the writes.
    _, hold_cost, _, _ = _simulate(
        [current] * length, room_c, prices, outdoor, upper_limits, lower_limits,
        normal_mask, target_mask, actuator, flow_curve, plant, comfort, config, current,
        coast_floors,
    )

    # Two tiers, because the band and the floor mean different things. The band is
    # what the house is meant to live in; the floor is the point where a cheap plan
    # stops being acceptable at all. Pricing the band edge (weight_band) was not
    # enough: at 5 SEK per kelvin-hour the search happily sat 0.2 K below the band
    # for a whole evening to save 2 SEK. So a candidate that holds the band always
    # beats one that merely holds the floor, whatever the price.
    in_band = None
    floor_only = None
    fallback = None
    tail_blocked = None
    band_scored = []
    floor_scored = []
    for index in range(len(schedules)):
        schedule = schedules[index]
        rooms, cost, min_room, min_room_normal = _simulate(
            schedule, room_c, prices, outdoor, upper_limits, lower_limits, normal_mask,
            target_mask, actuator, flow_curve, plant, comfort, config, current, coast_floors,
        )
        # What the schedule leaves the knob on has to be an offset the house can
        # live on. Without this, a plan that coasts all day and never arrives at its
        # own equilibrium looks cheap: the horizon ends before the room gets there.
        # That is how a larger thermal mass turned into a permanent setback the
        # moment the capacity was raised -- the model had no interval in which the
        # house repaid the debt, so the debt was free.
        #
        # Judged at the floor rather than the band, because a coast is supposed to
        # run to the end of an expensive stretch: a -1 tail settles at 20.5 C, which
        # is a bad place to live but is still a coast, while a -2 tail settles at
        # 19.4 C and is a slow way of taking the house below the floor.
        tail_flow = flow_curve[-1] + actuator.flow_shift(schedule[-1])
        tail_equilibrium = plant.equilibrium_room(tail_flow, outdoor[-1])
        band_equilibrium = _band_equilibrium(
            schedule, normal_mask, worst_normal, flow_curve, outdoor, curve_equilibrium,
            actuator, plant,
        )
        candidate = (cost, index, schedule, rooms, min_room, min_room_normal, tail_equilibrium)
        # Only when the horizon ends *outside* a coast. A plan whose last interval is
        # still expensive is supposed to be coasting then -- the mask is what ends the
        # coast, and the next tick replans. Applying the guard there rejected the deep
        # plan on 2026-12-03 for ending on a -4 during a 7 SEK morning, and a flat
        # one-step plan won by 12 SEK instead.
        holds_tail = normal_mask[-1] == 0 or tail_equilibrium >= comfort.floor - 1e-9
        if (
            band_equilibrium >= comfort.band_low - 1e-9
            and min_room >= comfort.floor - 1e-9
            and holds_tail
        ):
            band_scored.append((cost, index))
            if in_band is None or cost < in_band[0]:
                in_band = candidate
        elif min_room >= comfort.floor - 1e-9:
            floor_scored.append((cost, index))
            if floor_only is None or cost < floor_only[0]:
                floor_only = candidate
            if (
                band_equilibrium >= comfort.band_low - 1e-9
                and (tail_blocked is None or cost < tail_blocked[0])
            ):
                tail_blocked = candidate
        elif fallback is None or cost < fallback[0]:
            fallback = candidate

    feasible = in_band is not None or floor_only is not None
    chosen = in_band
    if chosen is None:
        chosen = floor_only
    if chosen is None:
        chosen = fallback
    scored = band_scored if band_scored else floor_scored
    if chosen is None:
        step = actuator.max_step()
        schedule = [step] * length
        rooms, cost, min_room, min_room_normal = _simulate(
            schedule, room_c, prices, outdoor, upper_limits, lower_limits, normal_mask,
            target_mask, actuator, flow_curve, plant, comfort, config, current, coast_floors,
        )
        tail_flow = flow_curve[-1] + actuator.flow_shift(schedule[-1])
        chosen = (
            cost, -1, schedule, rooms, min_room, min_room_normal,
            plant.equilibrium_room(tail_flow, outdoor[-1]),
        )

    cost, index, schedule, rooms, min_room, normal_min, tail_equilibrium = chosen
    notes = []
    if not feasible:
        notes.append(
            "no candidate holds the comfort floor; minimum " + str(round(min_room, 1))
            + " C, warmest offset " + str(actuator.max_step())
        )
    elif in_band is None:
        if tail_blocked is not None and tail_blocked[0] <= floor_only[0]:
            notes.append(
                "no plan returns the knob to an offset that holds the band; the cheapest "
                + str(tail_blocked[2][-1]) + " step end settles at "
                + str(round(tail_blocked[6], 1)) + " C"
            )
        else:
            notes.append(
                "no candidate holds the comfort band; cheapest that holds the floor dips to "
                + str(round(min_room, 1)) + " C"
            )
    if min(schedule) == actuator.min_step():
        notes.append("cold end of the reachable range in use")
    if max(schedule) == actuator.max_step():
        notes.append("warm end of the reachable range in use")
    if min_room <= min(coast_floors) + 1e-6:
        notes.append(
            "coast spent its " + str(round(drop, 1)) + " K budget and the pump holds from "
            + str(round(min_room, 2)) + " C"
        )
    notes.append(
        "hold " + ("%+d" % hold) + " settles " + str(round(hold_equilibrium[0], 1))
        + " C at " + str(round(mean_outdoor, 1)) + " C outdoor"
    )
    if max_depth < 1:
        notes.append("outdoor interlock: no coast on this horizon")
    notes.append("chosen from " + str(len(schedules)) + " candidates over " + str(length) + " intervals")
    scored.sort()
    candidates = tuple(
        [(int(schedules[entry[1]][0]), round(entry[0], 3)) for entry in scored[:3]]
    )

    return Plan(
        offsets=tuple([int(step) for step in schedule]),
        room=tuple([round(value, 3) for value in rooms]),
        cost=round(cost, 3),
        feasible=feasible,
        min_room=round(min_room, 3),
        first_step=int(schedule[0]),
        notes=tuple(notes),
        candidates=candidates,
        min_room_normal=round(normal_min, 3),
        tail_equilibrium=round(tail_equilibrium, 3),
        hold_cost=round(hold_cost, 3),
        hold_step=int(hold),
        hold_equilibrium=round(hold_equilibrium[0], 3),
        coast_depth=int(max_depth),
    )


def origin_step(actuator, last_step, knob_reading):
    """Where the knob is now: the last offset we commanded, else its echo.

    A fresh install has commanded nothing, and assuming offset 0 while the panel sits
    at -4 makes the plan think the knob is four steps from where it is: it would call
    an offset the knob already holds a move, and write it again. The echo is not a
    readback, so it is used only as the starting point, never as the setting of record.
    """
    if last_step is not None:
        return int(last_step)
    if knob_reading is None:
        return 0
    try:
        reading = float(knob_reading)
    except (TypeError, ValueError):
        return 0
    return actuator.clamp(actuator.step_for_reading(reading))


# --------------------------------------------------------------------------
# policy: may this plan be written, and is the data good enough
# --------------------------------------------------------------------------

MODE_OFF = "off"
MODE_SHADOW = "shadow"
MODE_ADVISE = "advise"
MODE_ACT = "act"
MODES = (MODE_OFF, MODE_SHADOW, MODE_ADVISE, MODE_ACT)


@dataclass(frozen=True)
class PolicyConfig:
    # The living-room sensor is a sleepy battery device: it reports about every
    # 30 minutes and reads `unavailable` in between. A 1800 s bound would treat a
    # perfectly healthy sensor as stale for part of every cycle; 2400 s still
    # catches a device that has actually stopped.
    max_room_age_s: float = 2400.0
    min_price_coverage_h: float = 12.0
    fallback_step: str = "warmest"
    # The knob number is an optimistic echo and the panel applies a new placement
    # on its own poll cycle: measured on this pump, the echo lagged the write by
    # about three seconds and the write script gave up waiting for it before that.
    # Comparing inside this window reads our own write as someone else's, and
    # demotes a working controller to shadow on its first successful write.
    echo_grace_s: float = 90.0
    # How many consecutive disagreeing readings count as a foreign write. Two, so a
    # single sample inside the panel's apply window cannot demote anything: the very
    # next tick sees the settled echo and the count resets.
    override_strikes: int = 2
    # A write has to be worth something. Measured over six days of `act` to 2026-12-10:
    # 52 writes, 24 of them within ninety minutes of the previous one, the knob sitting
    # on 0 or -1 for 117 of 138 hours, and an achieved arbitrage of 0.00 SEK/kWh
    # because the offset changed shape without changing which hours the pump ran in.
    # So: inside the dwell window a write needs the plan to beat simply keeping the
    # knob where it is by this much. One krona is roughly three quarters of an hour of
    # compressor time at 2 kW and 2.7 SEK/kWh -- small enough that a real coast clears
    # it, large enough that a price wobble does not.
    min_move_gain_sek: float = 1.0
    # ...and nothing at all for this long after a write. The storms were 12-07
    # 00:15/00:30/00:45/01:00/01:15 alternating 128<->115: five round trips in an hour
    # and a quarter, each one a fresh coast that the next tick decided to undo.
    min_dwell_s: float = 3600.0


@dataclass(frozen=True)
class Health:
    """Everything the policy needs to know about the world beyond the plan."""

    mode: str = MODE_SHADOW
    emulating: bool = True
    display_polled: bool = True
    main_screen: bool = True
    room_age_s: float = 0.0
    price_coverage_h: float = 36.0
    observed_reading: Optional[float] = None
    last_step: Optional[int] = None
    # Seconds since our last successful write; large when there has never been one.
    since_write_s: float = 1.0e9
    # Consecutive ticks, including this one, on which the knob echo disagreed with
    # the offset we believe is set. One reading is not evidence: the panel takes a
    # few seconds to apply a placement, and a sibling context evaluating in that
    # window used to demote the controller on its own write.
    override_strikes: int = 0


@dataclass(frozen=True)
class Decision:
    write: bool
    step: Optional[int]
    reason: str
    advisories: Tuple[str, ...] = ()
    demote: bool = False


def echo_disagrees(
    actuator: Actuator,
    last_step: Optional[int],
    observed_reading: Optional[float],
    since_write_s: float,
    grace_s: float,
) -> bool:
    """True when the knob echo contradicts the offset we believe is set.

    Silent inside the grace window: right after a write the panel still reports the
    previous placement, and that is not a foreign write. Outside it, a disagreement
    is only *one* sample -- the caller counts consecutive ones and ``decide`` demotes
    on the second, so a single stale read cannot take the controller out of `act`.
    """
    if last_step is None or observed_reading is None:
        return False
    if since_write_s < grace_s:
        return False
    return abs(float(observed_reading) - actuator.reading(last_step)) > 0.5


def _sign(step) -> str:
    """+3 / -3 / 0, for text that names an offset."""
    try:
        value = int(step)
    except (TypeError, ValueError):
        return "?"
    return ("+" + str(value)) if value > 0 else str(value)


def probe_decision(step, mode, last_step, advisories=()):
    """The probe's decision, or None when the plan keeps the knob.

    A probe is a measurement, not an authority, so the mode outranks it: `off` and
    `shadow` exist to stop writes, and a running probe used to be the exception that
    wrote anyway. It is also a *held* offset, which means re-commanding the same step
    is not a write -- otherwise every tick would poke the knob for nothing.
    """
    if step is None or mode != MODE_ACT:
        return None
    return Decision(
        write=int(step) != last_step,
        step=int(step),
        reason="probe",
        advisories=tuple(advisories),
    )


def decide(
    *,
    plan: Plan,
    health: Health,
    actuator: Optional[Actuator] = None,
    config: Optional[PolicyConfig] = None,
) -> Decision:
    """Gate a plan on mode, data health and manual override.

    The order matters: data problems outrank the plan, and a foreign write
    outranks everything except being switched off. ``demote`` asks the caller to
    drop to shadow, because a controller with no readback that has lost the knob
    cannot tell its own writes from someone else's.
    """
    actuator = actuator or Actuator()
    config = config or PolicyConfig()
    advisories: List[str] = []

    if health.mode == MODE_OFF:
        return Decision(write=False, step=None, reason="mode_off")

    step = plan.first_step
    if not plan.feasible:
        step = actuator.max_step() if config.fallback_step == "warmest" else actuator.clamp(plan.first_step)
        advisories.append(
            "plan cannot hold " + str(round(plan.min_room, 1)) + " C; using offset "
            + str(step) + " instead"
        )

    if health.mode != MODE_ACT:
        return Decision(write=False, step=None, reason="mode_" + health.mode, advisories=tuple(advisories))

    if health.room_age_s > config.max_room_age_s:
        return Decision(write=False, step=None, reason="stale_room", advisories=tuple(advisories))
    if health.price_coverage_h < config.min_price_coverage_h:
        return Decision(write=False, step=None, reason="prices_incomplete", advisories=tuple(advisories))
    if not health.emulating:
        return Decision(write=False, step=None, reason="emulation_off", advisories=tuple(advisories))
    if not health.display_polled:
        return Decision(write=False, step=None, reason="display_not_polled", advisories=tuple(advisories))
    if not health.main_screen:
        return Decision(write=False, step=None, reason="setting_screen", advisories=tuple(advisories))

    if health.override_strikes >= config.override_strikes and health.last_step is not None:
        expected = actuator.reading(health.last_step)
        observed = health.observed_reading
        advisories.append(
            "knob reads " + (str(int(round(float(observed)))) if observed is not None else "?")
            + ", expected " + str(expected) + " on " + str(health.override_strikes)
            + " ticks running: something else wrote it"
        )
        return Decision(
            write=False, step=None, reason="manual_override", advisories=tuple(advisories), demote=True
        )

    if health.last_step is not None and step == health.last_step:
        return Decision(write=False, step=step, reason="unchanged", advisories=tuple(advisories))

    # One step away from the curve is not worth a write: measured over six days, the
    # pump's duty cycle on offset -1 was the same as on offset 0. Coming back toward
    # the curve is always allowed, because that is the correction, not a new bet.
    if (
        health.last_step is not None
        and abs(int(step) - int(health.last_step)) == 1
        and abs(int(step)) > abs(int(health.last_step))
        and abs(int(step)) <= 1
    ):
        advisories.append(
            "holding: one step off the curve (offset " + _sign(step) + ") is measured not to"
            " change the compressor's duty cycle, so it is not worth a write"
        )
        return Decision(write=False, step=step, reason="one_step", advisories=tuple(advisories))

    # Inside the dwell window, a write has to beat staying put by something. The plan
    # carries its own answer: ``hold_cost`` is what the horizon costs with the knob left
    # where it is, priced the same way as the plan itself.
    #
    # Releasing a setback is exempt: the plan has stopped wanting the coast, and holding
    # the house cold because a timer says so is the failure mode that costs the owner
    # more than any flapping does.
    releasing = health.last_step is not None and abs(int(step)) < abs(int(health.last_step))
    if (
        health.last_step is not None
        and plan.hold_cost is not None
        and not releasing
        and health.since_write_s < config.min_dwell_s
    ):
        gain = plan.hold_cost - plan.cost
        if gain < config.min_move_gain_sek:
            advisories.append(
                "holding: the plan is worth " + str(round(gain, 2)) + " SEK over staying on "
                + _sign(health.last_step) + ", under the " + str(config.min_move_gain_sek)
                + " SEK a write has to buy inside " + str(int(config.min_dwell_s / 60.0)) + " min"
            )
            return Decision(write=False, step=step, reason="immaterial", advisories=tuple(advisories))

    return Decision(write=True, step=step, reason="write", advisories=tuple(advisories))


def fingerprint() -> str:
    """A short description of this module's own defaults, for the wire.

    Published by the app so the version actually running can be read from an
    entity instead of inferred: pyscript can leave a previous load's triggers
    alive after a reload, and that context holds whichever module object it
    imported. A fingerprint that reports the planner's real defaults is the only
    cheap way to tell "the new code is running" from "an old context is still
    answering".
    """
    config = PlanConfig()
    plant = Plant()
    parts = [
        "rev" + CORE_REV,
        "cap" + str(plant.room_capacity_kwh_per_k),
        "env" + str(plant.envelope_kw_per_k),
        # The descent budget and the depth menu change what a coast can reach, so a
        # context that lacks them is not the same controller even with identical prices
        # in front of it.
        "drop" + str(config.coast_max_drop_k),
        "depth" + str(len(config.coast_depths)) + "to" + str(config.coast_depths[-1]),
        "pre" + str(len(config.preheat_steps)),
        "ladder" + str(len(config.ladder_steps)),
        "mildq" + str(config.moderate_quantile),
        "cold" + str(config.coast_min_outdoor_c),
        "smooth" + str(config.smooth_intervals),
        "move" + str(config.move_penalty),
        "start" + str(config.start_penalty),
        "lag" + str(config.flow_lag_min),
        "lead" + str(config.coast_lead_min),
        "trail" + str(config.coast_trail_min),
        "horizon" + str(config.horizon_h),
    ]
    return "/".join(parts)


def is_stale(loaded_at: float, newest_mtime: float, slack_s: float = 1.0) -> bool:
    """True when the source on disk is newer than when this load started.

    A pyscript context that survived a reload keeps running its triggers with the
    module object it imported at its own load, so it can quietly answer with an
    old planner or, worse, write an offset an old planner chose. Nothing inside
    that context knows it is stale; the files do, so the files are what it is
    asked. Failing open is deliberate: an unreadable mtime must not stop a
    correct instance from running.
    """
    try:
        return float(newest_mtime) > float(loaded_at) + float(slack_s)
    except (TypeError, ValueError):
        return False


def write_age_s(now_s: float, remembered, persisted) -> float:
    """Seconds since our last write, preferring what this process remembers.

    ``persisted`` is the value of ``pyscript.nibeopt_written_at``, and a state entity
    read back through pyscript's cache can still hold the value it had *before* the
    write. On 2026-12-02 that made the echo grace window look long expired three
    seconds after a write: the controller read the knob echo before the panel had
    applied the new placement, called it a foreign write, and demoted itself to
    shadow twice in one day -- which read from the outside as "I had to set act
    again". What this process remembers cannot go stale, so it wins.

    Returning "forever" when neither is usable is deliberate: an unknown write time
    must not silence the foreign-write check indefinitely.
    """
    if remembered is not None:
        try:
            return max(0.0, float(now_s) - float(remembered))
        except (TypeError, ValueError):
            pass
    try:
        return max(0.0, float(now_s) - float(persisted))
    except (TypeError, ValueError):
        return 1.0e9


# --------------------------------------------------------------------------
# arbitrage: did the plan actually buy cheap electricity
# --------------------------------------------------------------------------


@dataclass(frozen=True)
class Arbitrage:
    """Compressor time, attributed to the price of the interval it was spent in.

    Two accumulators, both in minutes: the compressor's own runtime and the clock.
    The first prices what the pump did; the second is the plain average over the same
    stretch, which is what the day would have cost at a flat duty cycle. The
    difference between the two prices is the arbitrage, and it is the only number that
    tells a controller that shifts heating into cheap hours from one that merely moves
    a knob around: measured over six days of `act` to 2026-12-10, the knob was written
    52 times and the arbitrage was 0.00 SEK/kWh -- 139 hours of runtime, priced at
    2.72 against a plain mean of 2.72.

    Kept in minutes rather than hours because the compressor cycles several times an
    hour and the arithmetic has to survive being summed from transitions.

    ``skipped_min`` is time that could not be priced at all. It is dropped from both
    ratios rather than counted as free electricity, and it is kept so that a gap shows
    up as a gap instead of as a suspiciously good day.
    """

    run_min: float = 0.0
    run_price_min: float = 0.0
    clock_min: float = 0.0
    clock_price_min: float = 0.0
    skipped_min: float = 0.0


def attribute(acc: Arbitrage, *, price, minutes, running) -> Arbitrage:
    """Add one stretch of elapsed time at one price; return a new accumulator.

    ``running`` is whether the compressor was on for the stretch, which is what makes
    the runtime-weighted price different from the clock's. A stretch with no usable
    price is dropped from both sides and counted in ``skipped_min``: counting it as
    zero would pull both means toward zero and manufacture an arbitrage out of a broken
    price sensor, and counting it in the clock alone would pull one of them.
    """
    try:
        elapsed = max(0.0, float(minutes))
    except (TypeError, ValueError):
        return acc
    if elapsed <= 0.0:
        return acc
    try:
        cost = float(price)
    except (TypeError, ValueError):
        return Arbitrage(
            acc.run_min, acc.run_price_min, acc.clock_min, acc.clock_price_min,
            acc.skipped_min + elapsed,
        )
    on = bool(running)
    return Arbitrage(
        run_min=acc.run_min + (elapsed if on else 0.0),
        run_price_min=acc.run_price_min + (elapsed * cost if on else 0.0),
        clock_min=acc.clock_min + elapsed,
        clock_price_min=acc.clock_price_min + elapsed * cost,
        skipped_min=acc.skipped_min,
    )


def summarise(acc: Arbitrage, *, electric_kw: float = 2.0, min_runtime_min: float = 30.0) -> dict:
    """The day's arbitrage report.

    ``arbitrage`` is in SEK/kWh and signed: positive means the compressor ran in hours
    cheaper than the day's own average, which is the thing the plan is trying to do.
    ``saving_sek`` multiplies it by the runtime and an assumed electrical draw, so it
    is a rough figure -- the draw is not measured -- and it is labelled as one.

    Below ``min_runtime_min`` of runtime the ratio is reported as None rather than as a
    number: a quarter of an hour that happened to fall in a cheap interval is not
    evidence of anything, and a dashboard that shows 4.00 SEK/kWh on the first tick of
    a morning teaches the owner to ignore it.
    """
    run_h = acc.run_min / 60.0
    clock_h = acc.clock_min / 60.0
    report = {
        "run_h": round(run_h, 2),
        "clock_h": round(clock_h, 2),
        "mean_price": None,
        "runtime_price": None,
        "arbitrage": None,
        "saving_sek": None,
        "skipped_h": round(acc.skipped_min / 60.0, 2),
        "note": "",
    }
    if clock_h <= 0.0:
        report["note"] = "no time recorded yet"
        return report
    report["mean_price"] = round(acc.clock_price_min / acc.clock_min, 3)
    if acc.run_min < float(min_runtime_min):
        report["note"] = (
            "only " + str(int(round(acc.run_min))) + " min of compressor runtime so far; "
            "the weighted price needs " + str(int(min_runtime_min)) + " min to mean anything"
        )
        return report
    runtime_price = acc.run_price_min / acc.run_min
    report["runtime_price"] = round(runtime_price, 3)
    report["arbitrage"] = round(report["mean_price"] - runtime_price, 3)
    report["saving_sek"] = round(
        (report["mean_price"] - runtime_price) * run_h * float(electric_kw), 2
    )
    return report


def prune_stretches(rows, now_s, hours=24.0):
    """Accrual stretches trimmed to a window, in place-safe copy form.

    ``rows`` are ``[end_epoch, price, minutes, running]`` -- the shape the app banks on
    every compressor transition. A stretch that straddles the window's start keeps only
    the part inside it, so a rolling window means the same thing at any minute of the
    day rather than inheriting whole stretches from outside.

    A stretch banked while the price was unreadable keeps its minutes and loses its
    price: the clock is the thing the window is made of, and dropping the row would make
    the window lie about how many hours it covers.
    """
    edge = float(now_s) - float(hours) * 3600.0
    kept = []
    for row in rows:
        try:
            end = float(row[0])
            minutes = float(row[2])
            running = bool(row[3])
        except (TypeError, ValueError, IndexError):
            continue
        try:
            price = None if row[1] is None else float(row[1])
        except (TypeError, ValueError, IndexError):
            price = None
        if minutes <= 0.0:
            continue
        start = end - minutes * 60.0
        if end <= edge:
            continue
        if start < edge:
            minutes = (end - edge) / 60.0
            start = edge
        if minutes <= 0.0:
            continue
        kept.append([end, price, minutes, running])
    return kept


def append_stretch(rows, now_s, price, minutes, running, hours=26.0):
    """Bank one stretch on the ledger and trim it to the window, in one step.

    The append and the trim belong together: a ledger that is written without being
    trimmed grows without bound, and one trimmed without the append loses the stretch
    that just ended. A ledger is a list of rows, not a state -- it belongs in a file, and
    this is the only thing the writing side has to get right.
    """
    try:
        end = float(now_s)
        length = float(minutes)
    except (TypeError, ValueError):
        return list(rows) if isinstance(rows, list) else []
    kept = list(rows) if isinstance(rows, list) else []
    if length > 0.0:
        try:
            kept.append([end, None if price is None else float(price), length, bool(running)])
        except (TypeError, ValueError):
            pass
    return prune_stretches(kept, end, hours)


def arbitrage_grid(rows, now_s, hours=24.0, interval_min=15.0):
    """The same stretches on a fixed time grid: ``[start_epoch, price, run_fraction]``.

    One row per interval, price time-weighted inside it, run fraction in 0..1. This is
    the series a chart draws; the totals are computed from the stretches, not from the
    grid, because buckets lose a few seconds at the edges and the money should not.

    The grid is snapped to the interval, so a bucket lines up with the price step it is
    about: the tariff changes on the quarter hour, and a window anchored to "now" would
    otherwise draw quarter-hour columns that each straddle two prices.
    """
    interval = float(interval_min) * 60.0
    end_s = float(now_s)
    window_start = end_s - float(hours) * 3600.0
    start_s = math.floor(window_start / interval) * interval
    count = int(math.ceil((end_s - start_s) / interval))
    slots = []
    for k in range(count):
        slot_start = start_s + k * interval
        slot_end = slot_start + interval
        if slot_end <= window_start:
            # snapped backwards past the window: that slot is not part of it
            continue
        clock = 0.0
        running = 0.0
        priced = 0.0
        priced_clock = 0.0
        for row in rows:
            row_end = float(row[0])
            minutes = float(row[2])
            row_start = row_end - minutes * 60.0
            overlap = min(row_end, slot_end) - max(row_start, slot_start)
            if overlap <= 0.0:
                continue
            clock += overlap
            if row[3]:
                running += overlap
            if row[1] is None:
                continue
            priced_clock += overlap
            priced += overlap * float(row[1])
        if clock <= 0.0 or priced_clock <= 0.0:
            slots.append([int(slot_start * 1000.0), None, 0.0 if clock <= 0.0 else round(running / clock, 3)])
            continue
        slots.append(
            [int(slot_start * 1000.0), round(priced / priced_clock, 3), round(running / clock, 3)]
        )
    return slots


def rolling_arbitrage(rows, now_s, hours=24.0, interval_min=15.0, electric_kw=1.8,
                     min_runtime_min=30.0):
    """The last ``hours`` of compressor time, priced against the same hours' mean.

    Same arithmetic as ``summarise`` -- runtime-weighted price against the plain mean --
    but over a window that slides instead of over today, and with the series a chart
    needs. ``headroom`` answers the other half of the question: the same runtime spent
    in the window's cheapest intervals would have averaged this instead, so the gap
    between achieved and cheapest is money the controller left on the table.
    """
    kept = prune_stretches(rows, now_s, hours)
    clock_min = 0.0
    clock_price_min = 0.0
    priced_min = 0.0
    run_min = 0.0
    run_price_min = 0.0
    for row in kept:
        clock_min += row[2]
        if row[1] is None:
            continue
        priced_min += row[2]
        clock_price_min += row[2] * row[1]
        if row[3]:
            run_min += row[2]
            run_price_min += row[2] * row[1]
    grid = arbitrage_grid(kept, now_s, hours, interval_min)
    report = {
        "hours": round(float(hours), 2),
        "clock_h": round(clock_min / 60.0, 2),
        "run_h": round(run_min / 60.0, 2),
        "skipped_h": round((clock_min - priced_min) / 60.0, 2),
        "mean_price": None,
        "runtime_price": None,
        "arbitrage": None,
        "kwh": None,
        "saving_sek": None,
        "headroom_price": None,
        "headroom_sek": None,
        "note": "",
        "series": [],
    }
    if priced_min <= 0.0:
        report["note"] = (
            "no time recorded in the window yet"
            if clock_min <= 0.0
            else "the window has hours but no price to weigh them with"
        )
        report["series"] = grid
        return report
    mean_price = clock_price_min / priced_min
    report["mean_price"] = round(mean_price, 3)
    if run_min < float(min_runtime_min):
        report["note"] = (
            "only " + str(int(round(run_min))) + " min of runtime in the window; "
            "the weighted price needs " + str(int(min_runtime_min)) + " min to mean anything"
        )
        report["series"] = grid
        return report
    runtime_price = run_price_min / run_min
    run_h = run_min / 60.0
    kwh = run_h * float(electric_kw)
    report["runtime_price"] = round(runtime_price, 3)
    report["arbitrage"] = round(mean_price - runtime_price, 3)
    report["kwh"] = round(kwh, 2)
    report["saving_sek"] = round((mean_price - runtime_price) * kwh, 2)
    prices = []
    for slot in grid:
        if slot[1] is not None:
            prices.append(float(slot[1]))
    if prices:
        prices.sort()
        needed = run_min / float(interval_min)
        cheapest = 0.0
        taken = 0.0
        for price in prices:
            if needed <= 0.0:
                break
            take = 1.0 if needed >= 1.0 else needed
            cheapest += price * take
            taken += take
            needed -= take
        if taken > 0.0:
            cheapest_price = cheapest / taken
            report["headroom_price"] = round(cheapest_price, 3)
            report["headroom_sek"] = round((mean_price - cheapest_price) * kwh, 2)
    report["series"] = grid
    return report


def pack_arbitrage(acc: Arbitrage) -> str:
    """One line, for a persisted scalar: run|runsek|clock|clocksum|skipped."""
    return "|".join(
        [
            str(round(acc.run_min, 3)),
            str(round(acc.run_price_min, 3)),
            str(round(acc.clock_min, 3)),
            str(round(acc.clock_price_min, 3)),
            str(round(acc.skipped_min, 3)),
        ]
    )


def unpack_arbitrage(text) -> Arbitrage:
    """Inverse of ``pack_arbitrage``; a fresh accumulator on anything unreadable."""
    try:
        parts = str(text).split("|")
        if len(parts) != 5:
            return Arbitrage()
        values = [float(part) for part in parts]
    except (TypeError, ValueError):
        return Arbitrage()
    return Arbitrage(
        run_min=values[0], run_price_min=values[1], clock_min=values[2],
        clock_price_min=values[3], skipped_min=values[4],
    )

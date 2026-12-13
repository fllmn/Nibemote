"""Heating curve and 1R1C plant sanity: the defaults have to be self-consistent."""

import pytest

import nibeopt_core as core


def test_cop_falls_with_a_hotter_flow_and_a_colder_outdoor():
    plant = core.Plant()
    assert plant.cop(40.0, 0.0) > plant.cop(40.0, -15.0)
    assert plant.cop(35.0, 0.0) > plant.cop(45.0, 0.0)
    assert plant.cop_min <= plant.cop(45.0, -20.0) <= plant.cop_max


def test_no_heat_when_the_water_is_cold_than_the_room():
    plant = core.Plant()
    assert plant.heat_kw(20.0, 21.0) == 0.0
    assert plant.heat_kw(21.0, 21.0) == 0.0
    assert plant.heat_kw(30.0, 21.0) > 0.0


def test_default_curve_holds_the_house_at_the_measured_anchor():
    # Measured: 37.7 C of flow setpoint at 4.1 C outdoor, house near 21 C.
    plant, curve = core.Plant(), core.Curve()
    assert curve.flow(4.1) == pytest.approx(37.7, abs=0.3)
    held = plant.next_room(21.0, 4.1, curve.flow(4.1), 0.25)
    assert held == pytest.approx(21.0, abs=0.06)


def test_one_step_has_plausible_room_authority():
    gain = core.Plant().steady_room_gain_per_step(core.Actuator(), core.Curve(), 4.1)
    assert 1.5 < gain < 4.0


def test_curve_rises_as_it_gets_colder_and_stays_clipped():
    curve = core.Curve()
    assert curve.flow(-20.0) > curve.flow(0.0) > curve.flow(15.0)
    assert 15.0 <= curve.flow(60.0) <= 80.0
    assert 15.0 <= curve.flow(-60.0) <= 120.0


def test_comfort_prices_the_floor_above_the_band():
    comfort = core.Comfort()
    at_target = comfort.cost(comfort.target_c, comfort.upper_limit(False))
    below_target = comfort.cost(21.0, comfort.upper_limit(False))
    below_band = comfort.cost(20.2, comfort.upper_limit(False))
    below_floor = comfort.cost(19.5, comfort.upper_limit(False))
    assert at_target == 0.0
    assert 0.0 < below_target < below_band < below_floor
    assert comfort.upper_limit(True) == pytest.approx(23.5)


def test_the_band_interior_is_not_free():
    """Without a price below the target the cheapest plan is always the coldest
    allowed one, which walks the knob down a step a day."""
    comfort = core.Comfort()
    assert comfort.cost(21.0, comfort.upper_limit(False)) > 0.0


def test_a_coast_may_dip_below_the_band_without_a_band_penalty():
    comfort = core.Comfort()
    normal = comfort.cost(20.2, comfort.upper_limit(False), comfort.band_low)
    coasting = comfort.cost(20.2, comfort.upper_limit(False), comfort.floor)
    assert normal > 0.0
    assert coasting == 0.0


def test_the_equilibrium_reproduces_the_measured_house():
    """37.7 C of flow at 4.6 C outdoor held the living room at 21.6-21.9 C on the
    machine, and that is the anchor the radiator law is fitted to."""
    plant = core.Plant()
    assert plant.equilibrium_room(37.7, 4.6) == pytest.approx(21.8, abs=0.3)
    # one step down costs about 1.1 K of steady-state room, measured
    assert plant.equilibrium_room(37.7 - core.STEP_K, 4.6) == pytest.approx(20.7, abs=0.3)


def test_a_coast_may_skip_the_target_charge_but_a_mild_tilt_may_not():
    """Whether an interval may dip below the band and whether being below the target
    is free are separate questions. Suspending both together let a flat price day
    become a permanent setback."""
    comfort = core.Comfort()
    upper = comfort.upper_limit(False)
    deep = comfort.cost(21.0, upper, comfort.floor, False)
    mild = comfort.cost(21.0, upper, comfort.floor, True)
    coupled = comfort.cost(21.0, upper, comfort.floor)
    assert deep == 0.0
    assert mild > 0.0
    assert coupled == deep, "the default keeps the older coupling for existing callers"


def test_the_machine_refuses_to_let_a_deep_offset_run_away():
    """Measured 2026-12-04: the knob sat on -4 from 14:00 to 18:45 and the living room
    stopped at 21.79 C, about half a kelvin under the 22.3 C it held on offset 0.

    The radiator law alone says that offset settles at 16.9 C. What actually happens is
    that the machine's own controller sees the room falling, runs the compressor, and
    holds it -- so the model needs a floor, and the floor it needs is the descent
    budget below the hold (ADR-0017), not a 7 kWh sag below the curve.
    """
    plant, curve, actuator = core.Plant(), core.Curve(), core.Actuator()
    outdoor = 1.5
    start = 22.3
    config = core.PlanConfig()
    hold = core.hold_step_model(core.Comfort().target_c, outdoor, actuator, curve, plant)
    floor = plant.equilibrium_room(curve.flow(outdoor) + actuator.flow_shift(hold), outdoor)
    floor = floor - config.coast_max_drop_k
    cold_flow = curve.flow(outdoor) + actuator.flow_shift(-4)
    curve_flow = curve.flow(outdoor)
    room = start
    # Long enough to spend the whole budget: at 10 kWh/K and a 2.8 kW deficit the
    # first kelvin takes about four hours and the last one takes longer, so 40 h for a
    # 3 K budget (ADR-0019 raised it from 2 K, where 20 h was enough).
    for _ in range(160):
        heat = plant.held_kw(cold_flow, room, outdoor, curve_flow, floor, 0.25)
        loss = plant.envelope_kw_per_k * (room - outdoor)
        room = room + (heat - loss) * 0.25 / plant.room_capacity_kwh_per_k
    assert room == pytest.approx(floor, abs=0.15), (
        "the coast should stall at the coast floor, got " + str(round(room, 2))
    )
    # Well above where the offset alone would settle. The margin shrank when the budget
    # went to 3 K (ADR-0019): the floor now reaches most of the way down to the radiator
    # law's answer, which is the point of a wider budget.
    assert room > plant.equilibrium_room(cold_flow, outdoor) + 1.0, (
        "and above where the offset alone would take it"
    )


def test_a_room_the_curve_cannot_hold_gets_no_help_from_the_floor():
    """The stall is the machine refusing to *let* the room fall, which only means
    anything while the curve could still hold it. A room well above what offset 0 can
    sustain is short of heat, not coasting, and the floor must not invent the
    difference -- that would turn an under-heated house into a comfortable one on
    paper, which is the one failure mode this model must not have."""
    plant, curve = core.Plant(), core.Curve()
    outdoor = 1.5
    room = 25.0
    coast_floor = room - 0.7
    assert plant.heat_kw(curve.flow(outdoor), room) < plant.envelope_kw_per_k * (room - outdoor), (
        "fixture assumption: the curve cannot hold this room"
    )
    cold_flow = curve.flow(outdoor) - core.STEP_K
    assert plant.held_kw(cold_flow, room, outdoor, curve.flow(outdoor), coast_floor, 0.25) == (
        pytest.approx(plant.heat_kw(cold_flow, room))
    )


def test_a_room_above_the_coast_floor_is_coasting_normally():
    """Regression guard: the stall may not blunt a coast that has room left to give."""
    plant, curve, actuator = core.Plant(), core.Curve(), core.Actuator()
    outdoor = 4.0
    room = 21.5
    coast_floor = room - 2.0
    flow = curve.flow(outdoor) + actuator.flow_shift(-1)
    assert plant.held_kw(flow, room, outdoor, curve.flow(outdoor), coast_floor, 0.25) == pytest.approx(
        plant.heat_kw(flow, room)
    )

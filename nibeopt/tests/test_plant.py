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
    inside = comfort.cost(21.0, comfort.upper_limit(False))
    band = comfort.cost(20.2, comfort.upper_limit(False))
    floor = comfort.cost(19.5, comfort.upper_limit(False))
    assert inside == 0.0
    assert 0.0 < band < floor
    assert comfort.upper_limit(True) == pytest.approx(23.5)

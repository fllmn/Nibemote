"""The panel's own rows: reading hot water off a screen we do not control."""

import pytest

import nibeopt_core as core


def test_the_menu_number_is_read_out_of_row_four():
    assert core.panel_menu("1.0            18:45") == "1.0"
    assert core.panel_menu("2.0            22:00") == "2.0"
    assert core.panel_menu("8.1.1         Service") == "8.1.1"
    assert core.panel_menu("") == ""
    assert core.panel_menu(None) == ""


def test_a_bare_temperature_is_a_reading_and_a_setpoint_pair_is_not():
    """Row 2 is '  49.7°C' on the hot water menu and ' 34.6(38.4)°C' on the flow
    screen. Publishing the actual from the pair as a tank reading would be a
    measurement that is really a setpoint, so the parenthesis disqualifies it."""
    assert core.panel_value("    49.7°C") == pytest.approx(49.7)
    assert core.panel_value("   -3.2°C") == pytest.approx(-3.2)
    assert core.panel_value(" 34.6(38.4)°C") is None
    assert core.panel_value("") is None
    assert core.panel_value("Normal") is None


def test_the_tank_only_reads_when_the_panel_is_on_the_hot_water_menu():
    """The flow screen and the hot water screen share row 2 and row 4's shape; only
    the menu number separates them. A panel left on 2.0 must publish nothing."""
    assert core.tank_temperature("    49.7°C", "1.0            18:45") == pytest.approx(49.7)
    assert core.tank_temperature(" 34.6(38.4)°C", "2.0            22:00") is None
    assert core.tank_temperature("    49.7°C", "2.0            22:00") is None
    assert core.tank_temperature("    49.7°C", "8.1.1         Service") is None
    # the menu number is configurable, because the menu type can move it
    assert core.tank_temperature("    49.7°C", "1.1            18:45", menu="1.1") == pytest.approx(49.7)


def _series(start_s, start_c, per_hour, count, step_s=600):
    return [(start_s + k * step_s, start_c + per_hour * (k * step_s) / 3600.0) for k in range(count)]


def test_the_decay_is_fitted_and_projected_onto_the_charge_point():
    """Measured 2026-12-04: 48.9 C at 14:30 falling to 40.1 by 15:23, and the pump
    started charging at 15:23. 1.0 K/h from 48.9 reaches 40 C in nine of them."""
    samples = _series(0.0, 48.9, -1.0, 10)
    assert core.tank_slope_c_per_h(samples) == pytest.approx(-1.0, rel=0.01)
    eta = core.hours_to_charge(samples, 40.0)
    assert eta == pytest.approx((48.9 + (-1.0) * 1.5 - 40.0) / 1.0, rel=0.05)


def test_a_tank_that_is_not_falling_is_not_forecast():
    """A charge in progress rises, and a tank that has just stopped falls at a
    crawl: neither says anything about when the next charge is due, and a
    confident number there would be worse than none."""
    assert core.hours_to_charge(_series(0.0, 45.0, +2.0, 10), 40.0) is None
    assert core.hours_to_charge(_series(0.0, 45.0, -0.05, 10), 40.0) is None
    # and there is a floor on how much history is needed
    assert core.tank_slope_c_per_h(_series(0.0, 45.0, -1.0, 2)) is None
    assert core.tank_slope_c_per_h(_series(0.0, 45.0, -1.0, 3, step_s=60)) is None


def test_a_tank_already_at_the_charge_point_is_due_now():
    # 41.5 falling at 1 K/h, sampled over half an hour: now at 41.0, so one hour left
    assert core.hours_to_charge(_series(0.0, 41.5, -1.0, 4), 40.0) == pytest.approx(1.0, rel=0.1)
    assert core.hours_to_charge(_series(0.0, 39.5, -1.0, 10), 40.0) == 0.0


def test_a_charge_in_progress_says_so_instead_of_forecasting():
    """A rising tank means the compressor is running for hot water, which is the one
    state worth naming: the house is getting nothing and the price is already paid.
    Measured 2026-12-04, a charge climbs at about 40 K/h."""
    rising = _series(0.0, 40.2, +40.0, 10)
    assert core.tank_is_charging(rising)
    assert core.dhw_forecast(rising, 40.0) == ("charging", 0.0)
    falling = _series(0.0, 45.0, -1.0, 10)
    assert not core.tank_is_charging(falling)
    assert core.dhw_forecast(falling, 40.0)[0] == "due"


def test_a_forecast_beyond_the_horizon_is_not_a_forecast():
    """A tank at 52 C cooling at 0.45 K/h is due in 26 hours, and that is a lie
    dressed as a forecast: somebody will have had a shower first. The first cut
    published exactly that -- '11:13' the next morning -- from a four hour window
    that had really been seven minutes of one-second samples."""
    slow = _series(0.0, 52.0, -0.45, 10)
    state, hours = core.dhw_forecast(slow, 40.0)
    assert (state, hours) == ("unknown", None)
    # and the same tank inside the horizon is a real answer
    assert core.hours_to_charge(slow, 40.0) > 24.0
    near = _series(0.0, 43.0, -0.45, 10)
    state, hours = core.dhw_forecast(near, 40.0)
    assert state == "due" and hours < 6.0

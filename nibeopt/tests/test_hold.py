"""The baseline: the offset that holds the house, and the slow correction to it.

ADR-0017 made the hold the centre the search draws around, and replaced a 7 kWh sag
with a descent budget in kelvin. These tests pin the three things that made that change
worth making: the hold is where the model says the house settles, the shapes are drawn
around it rather than around offset 0, and the budget -- not the thermal mass -- decides
how deep a coast may go.
"""

import pytest

import nibeopt_core as core


def test_the_hold_settles_the_house_on_the_target():
    """The whole point: an offset whose equilibrium is the temperature asked for."""
    plant, curve, actuator = core.Plant(), core.Curve(), core.Actuator()
    for target in (18.0, 19.5, 21.5):
        for outdoor in (10.0, 4.0, 0.0, -2.6, -5.0):
            hold = core.hold_step_model(target, outdoor, actuator, curve, plant)
            settled = plant.equilibrium_room(
                curve.flow(outdoor) + actuator.flow_shift(hold), outdoor
            )
            assert settled == pytest.approx(target, abs=1.0), (
                "hold " + str(hold) + " settles " + str(round(settled, 2))
                + " C where " + str(target) + " C was asked for, at " + str(outdoor) + " C outdoor"
            )


def test_a_colder_target_asks_for_a_deeper_hold():
    """Ordering, so a target change cannot invert the baseline by accident."""
    plant, curve, actuator = core.Plant(), core.Curve(), core.Actuator()
    warm = core.hold_step_model(21.5, 0.0, actuator, curve, plant)
    cool = core.hold_step_model(18.0, 0.0, actuator, curve, plant)
    assert cool < warm


def test_the_hold_is_always_a_reachable_offset():
    """The knob cannot be asked for something the encoder cannot express."""
    plant, curve, actuator = core.Plant(), core.Curve(), core.Actuator()
    for outdoor in (15.0, 0.0, -15.0):
        for target in (14.0, 21.5, 26.0):
            assert actuator.reachable(core.hold_step_model(target, outdoor, actuator, curve, plant))


def test_the_bias_is_a_slow_integral_with_a_deadband_and_a_limit():
    """A stuck sensor or a week of open windows must not walk the knob away."""
    # Inside the deadband nothing moves: the room sensor's own resolution is noise.
    assert core.hold_bias_update(0.0, 0.1, 24.0) == 0.0
    # One kelvin of error for twelve hours is a fraction of a step, by design.
    slow = core.hold_bias_update(0.0, 1.0, 12.0)
    assert 0.2 < slow < 0.6
    # The same error over a day moves more, and the sign follows the error.
    assert core.hold_bias_update(0.0, 1.0, 24.0) > slow
    assert core.hold_bias_update(0.0, -1.0, 24.0) < 0.0
    # The limit holds whatever the error and the time.
    assert core.hold_bias_update(0.0, 40.0, 1000.0) == pytest.approx(3.0)
    assert core.hold_bias_update(0.0, -40.0, 1000.0) == pytest.approx(-3.0)
    # No error to read is not an error to integrate.
    assert core.hold_bias_update(1.5, None, 12.0) == 1.5


def test_a_measured_bias_moves_the_hold_and_stays_reachable():
    plant, curve, actuator = core.Plant(), core.Curve(), core.Actuator()
    plain = core.hold_step_estimate(19.0, -2.6, 0.0, actuator, curve, plant)
    warmer = core.hold_step_estimate(19.0, -2.6, 2.0, actuator, curve, plant)
    assert warmer == plain + 2
    assert actuator.reachable(core.hold_step_estimate(19.0, -2.6, 40.0, actuator, curve, plant))


def _peak_day(prices, outdoor, room, comfort, config):
    return core.make_plan(
        room_c=room, prices=prices, outdoor=outdoor, current_step=0,
        comfort=comfort, config=config,
    )


def test_the_shapes_are_drawn_around_the_hold_not_around_the_curve():
    """The defect ADR-0017 fixes. On a day the curve does not hold the house, the
    non-peak intervals used to sit on offset 0 -- out of band -- so every shaped
    candidate lost to a flat setback.
    """
    prices = [2.0] * 96
    for interval in range(44, 64):
        prices[interval] = 4.5
    outdoor = [-2.6] * 96
    comfort = core.comfort_from_limits(19.0, 16.5, 20.0)
    config = core.PlanConfig()
    plan = _peak_day(prices, outdoor, 18.62, comfort, config)
    assert plan.feasible
    assert plan.hold_step < 0, "the curve must not be what holds the house here"
    # The plan lives on its baseline, and the peak is answered below it.
    assert plan.hold_step in set(plan.offsets)
    assert min(plan.offsets) < plan.hold_step


def test_the_descent_budget_is_never_exceeded():
    """Whatever the depth menu offers, the room may only fall the budget below the hold."""
    prices = [2.0] * 96
    for interval in range(44, 64):
        prices[interval] = 4.5
    outdoor = [1.5] * 96
    comfort = core.comfort_from_limits(19.0, 16.5, 20.0)
    for drop in (0.5, 2.0, 4.0):
        config = core.PlanConfig(coast_max_drop_k=drop)
        plan = _peak_day(prices, outdoor, 18.9, comfort, config)
        assert plan.feasible
        assert plan.hold_equilibrium - plan.min_room <= drop + 0.05, (
            "a " + str(drop) + " K budget spent "
            + str(round(plan.hold_equilibrium - plan.min_room, 2)) + " K"
        )


def test_a_cold_snap_caps_the_depth_instead_of_offering_one():
    """A cold snap is not a coast: below the interlock the menu is truncated, so the
    search cannot spend an hour learning that."""
    prices = [2.0] * 96
    for interval in range(44, 64):
        prices[interval] = 4.5
    comfort = core.comfort_from_limits(19.0, 16.5, 20.0)
    cold = _peak_day(
        prices, [-12.0] * 96, 18.9, comfort, core.PlanConfig(coast_max_drop_k=6.0)
    )
    mild = _peak_day(
        prices, [1.5] * 96, 18.9, comfort, core.PlanConfig(coast_max_drop_k=6.0)
    )
    assert cold.coast_depth == core.PlanConfig().coast_depth_cold
    assert mild.coast_depth == max(core.PlanConfig().coast_depths)
    assert "outdoor interlock" not in "; ".join(cold.notes)


def test_the_search_can_reach_deep_when_the_budget_allows_it():
    """hold-1..hold-7 is a menu, and the shallow rungs must not be the only ones
    reachable: with a wide budget the peak gets a deep offset, not a two-step tilt."""
    prices = [2.0] * 96
    for interval in range(44, 64):
        prices[interval] = 4.5
    outdoor = [1.5] * 96
    comfort = core.comfort_from_limits(19.0, 16.5, 20.0)
    plan = _peak_day(prices, outdoor, 18.9, comfort, core.PlanConfig(coast_max_drop_k=3.0))
    assert plan.feasible
    assert plan.hold_step - min(plan.offsets) >= 4, (
        "the peak only got " + str(plan.hold_step - min(plan.offsets)) + " steps of coast"
    )


def test_the_hold_is_published_with_the_plan():
    """The baseline has to be auditable from the entity, not inferred from the trace."""
    prices = [2.0] * 96
    outdoor = [0.0] * 96
    plan = _peak_day(prices, outdoor, 21.0, core.Comfort(), core.PlanConfig())
    assert plan.hold_step == core.hold_step_model(core.Comfort().target_c, 0.0)
    assert plan.hold_equilibrium == pytest.approx(plan.room[0], abs=3.0)
    assert plan.coast_depth >= 1


def test_the_candidate_menu_has_no_duplicates():
    """Two identical schedules are one candidate scored twice.

    A preheat pair with ``preheat=0`` *is* the graded shape, and any offset the knob
    cannot reach clamps onto its neighbour. The published note counts the menu
    ("chosen from N candidates"), so the menu is what has to be distinct.
    """
    prices = [2.0] * 96
    for interval in range(44, 64):
        prices[interval] = 4.5
    outdoor = [-2.6] * 96
    config = core.PlanConfig()
    actuator = core.Actuator()
    plan = _peak_day(prices, outdoor, 18.62, core.Comfort(), config)
    schedules = core._schedules(
        prices,
        core._expensive_mask(prices, 4.0, config),
        core._expensive_mask(prices, 2.5, config),
        actuator,
        config,
        0,
        plan.hold_step,
        plan.coast_depth,
    )
    distinct = set(tuple(schedule) for schedule in schedules)
    assert len(schedules) == len(distinct), (
        str(len(schedules)) + " schedules, " + str(len(distinct)) + " of them distinct"
    )
    assert len(distinct) >= 10, "the menu should still be a menu: " + str(len(distinct))

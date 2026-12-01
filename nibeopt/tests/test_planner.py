"""The planner: reachability, comfort, price response, and a closed loop."""

import math

import pytest

import nibeopt_core as core

INTERVAL = 0.25


def flat(length, value):
    return [value] * length


def spend_of(offsets, prices, outdoor, room0, plant, curve, actuator):
    room = room0
    total = 0.0
    for k, step in enumerate(offsets):
        flow = curve.flow(outdoor[k]) + actuator.flow_shift(step)
        heat = plant.heat_kw(flow, room)
        total += prices[k] * heat * INTERVAL / plant.cop(flow, outdoor[k])
        room = plant.next_room(room, outdoor[k], flow, INTERVAL)
    return total


def test_plan_covers_the_horizon_and_respects_the_move_limit():
    length = 48
    plan = core.make_plan(
        room_c=21.0, prices=flat(length, 1.0), outdoor=flat(length, 0.0), current_step=0
    )
    assert len(plan.offsets) == length
    assert len(plan.room) == length + 1
    previous = 0
    for step in plan.offsets:
        assert abs(step - previous) <= core.PlanConfig().max_move_steps
        previous = step


def test_constant_prices_settle_at_the_bottom_of_the_band_and_stop_moving():
    # The band's lower edge is the cheapest legal temperature, and one step is
    # worth about 3 K here, so "settled" means one step cold with no chatter.
    plan = core.make_plan(
        room_c=21.0, prices=flat(24, 1.0), outdoor=flat(24, 0.0), current_step=0
    )
    assert plan.feasible
    assert len(set(plan.offsets[4:])) == 1
    comfort = core.Comfort()
    assert all(comfort.floor <= room <= comfort.upper_limit(False) for room in plan.room)


def test_cheap_hours_pay_for_the_expensive_ones():
    length = 48
    prices = flat(24, 0.5) + flat(8, 4.0) + flat(16, 0.5)
    outdoor = flat(length, 0.0)
    plan = core.make_plan(room_c=21.0, prices=prices, outdoor=outdoor, current_step=0)

    expensive = plan.offsets[24:32]
    preheat = plan.offsets[16:24]
    assert sum(expensive) / len(expensive) < sum(preheat) / len(preheat)
    assert plan.feasible
    assert min(plan.room) >= core.Comfort().floor - 1e-6
    assert max(plan.room) <= core.Comfort().upper_limit(True) + 0.2


def test_plan_beats_riding_the_curve():
    length = 48
    prices = flat(24, 0.5) + flat(8, 4.0) + flat(16, 0.5)
    outdoor = flat(length, 0.0)
    plant, curve, actuator = core.Plant(), core.Curve(), core.Actuator()
    plan = core.make_plan(
        room_c=21.0, prices=prices, outdoor=outdoor, current_step=0, plant=plant, curve=curve, actuator=actuator
    )
    baseline = spend_of(flat(length, 0), prices, outdoor, 21.0, plant, curve, actuator)
    assert plan.cost <= baseline + 1e-6


def test_a_plant_that_cannot_keep_up_is_reported_infeasible():
    weak = core.Plant(radiator_kw_per_k=0.02)
    length = 24
    plan = core.make_plan(
        room_c=21.0, prices=flat(length, 1.0), outdoor=flat(length, 0.0), current_step=0, plant=weak
    )
    assert not plan.feasible
    assert plan.min_room < core.Comfort().floor
    assert plan.notes


def test_offsets_stay_inside_the_reachable_range():
    actuator = core.Actuator()
    length = 48
    plan = core.make_plan(
        room_c=21.0,
        prices=flat(length, 1.0),
        outdoor=flat(length, -12.0),
        current_step=actuator.max_step(),
    )
    assert all(actuator.reachable(step) for step in plan.offsets)


def test_the_same_inputs_give_the_same_plan():
    prices = [math.sin(k / 5) + 1.5 for k in range(40)]
    outdoor = [math.cos(k / 7) - 3.0 for k in range(40)]
    first = core.make_plan(room_c=21.3, prices=prices, outdoor=outdoor, current_step=-1)
    second = core.make_plan(room_c=21.3, prices=prices, outdoor=outdoor, current_step=-1)
    assert first == second


def test_closed_loop_holds_the_floor_when_the_model_says_it_can():
    actuator, curve, plant, comfort = core.Actuator(), core.Curve(), core.Plant(), core.Comfort()
    prices = flat(16, 0.4) + flat(16, 3.0) + flat(16, 0.4) + flat(16, 3.0)
    outdoor = [-5.0 + 0.5 * math.sin(k / 8) for k in range(len(prices))]
    room = 21.0
    step = 0
    for k in range(len(prices)):
        plan = core.make_plan(
            room_c=room,
            prices=prices[k:],
            outdoor=outdoor[k:],
            current_step=step,
            actuator=actuator,
            curve=curve,
            plant=plant,
            comfort=comfort,
        )
        step = plan.first_step
        flow = curve.flow(outdoor[k]) + actuator.flow_shift(step)
        room = plant.next_room(room, outdoor[k], flow, INTERVAL)
        if k > 4:
            assert room >= comfort.floor - 0.35, f"room fell to {room:.2f} C at interval {k}"
    assert room <= comfort.upper_limit(True) + 0.5


def test_the_published_candidate_spread_is_ordered_and_contains_the_choice():
    prices = [1.0 + (k % 12) / 6.0 for k in range(96)]
    outdoor = [2.0 - (k % 24) / 8.0 for k in range(96)]
    plan = core.make_plan(room_c=21.2, prices=prices, outdoor=outdoor, current_step=0)
    assert plan.candidates
    costs = [cost for _, cost in plan.candidates]
    assert costs == sorted(costs)
    assert round(costs[0], 2) == round(plan.cost, 2)
    assert plan.candidates[0][0] == plan.first_step

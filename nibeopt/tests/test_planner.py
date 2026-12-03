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
    """Cheaper than the curve, or better on comfort — never both worse."""
    length = 48
    prices = flat(24, 0.5) + flat(8, 4.0) + flat(16, 0.5)
    outdoor = flat(length, 0.0)
    plant, curve, actuator = core.Plant(), core.Curve(), core.Actuator()
    plan = core.make_plan(
        room_c=21.0, prices=prices, outdoor=outdoor, current_step=0, plant=plant, curve=curve, actuator=actuator
    )
    only_curve = core.PlanConfig(constant_steps=(0,), expensive_steps=(), moderate_steps=(), cheap_steps=())
    baseline = core.make_plan(
        room_c=21.0, prices=prices, outdoor=outdoor, current_step=0,
        plant=plant, curve=curve, actuator=actuator, config=only_curve,
    )
    assert plan.cost <= baseline.cost + 1e-6 or plan.min_room_normal > baseline.min_room_normal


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


def evening_peak_prices(length=96, base=1.5, start=70, stop=94):
    """A day with one expensive evening block that ramps to its peak.

    The ramp matters: a flat block of 24 intervals *is* the 80th percentile of 96
    values, so nothing is strictly above it and every shape collapses to sitting on
    the curve. Real evenings arrive through a ramp, and so must these.
    """
    prices = []
    for k in range(length):
        if start <= k < stop:
            prices.append(3.2 + (k - start) * 0.05)
        else:
            prices.append(base + 0.2 * ((k % 8) / 8.0))
    return prices


def test_the_search_can_express_a_mild_coast():
    """The first candidate set jumped from the curve straight to -4, which walks the
    room through the band and is rejected, so every plan came out flat."""
    prices = evening_peak_prices()
    outdoor = [4.0] * 96
    plan = core.make_plan(room_c=21.6, prices=prices, outdoor=outdoor, current_step=0)
    assert plan.feasible
    assert len(set(plan.offsets)) > 1, "flat plan: no coast candidate could win"
    assert min(plan.offsets) < 0


def test_a_plan_that_holds_the_band_beats_a_cheaper_one_that_does_not():
    """The band is judged outside a coast: dipping below it while coasting is the
    point, living below it is not."""
    prices = evening_peak_prices()
    outdoor = [4.0] * 96
    comfort = core.Comfort()
    plan = core.make_plan(room_c=21.2, prices=prices, outdoor=outdoor, current_step=0)
    assert plan.min_room_normal >= comfort.band_low - 1e-6
    assert plan.min_room >= comfort.floor - 1e-6


def test_the_morning_ramp_gets_a_shallower_coast_than_the_evening_peak():
    """A single threshold at p80 ignored the climb from ~1.9 to ~2.4 at 07:00; the
    shallow tier is what answers it."""
    prices = [1.9] * 24 + [2.45] * 24 + [3.0] * 24 + [1.9] * 24
    plan = core.make_plan(room_c=21.7, prices=prices, outdoor=[4.0] * 96, current_step=0,
                          comfort=core.Comfort(floor=19.5))
    depths = list(plan.offsets)
    ramp = depths[24:48]
    peak = depths[48:72]
    assert min(ramp) < 0, "the moderate tier should answer the morning ramp"
    assert min(peak) <= min(ramp), "never coast shallower when electricity is dearer"


def test_short_cheap_gaps_inside_an_expensive_block_do_not_flap_the_knob():
    prices = evening_peak_prices()
    prices[80] = 1.2
    prices[81] = 1.2
    plan = core.make_plan(room_c=21.6, prices=prices, outdoor=[4.0] * 96, current_step=0)
    moves = [k for k in range(1, len(plan.offsets)) if plan.offsets[k] != plan.offsets[k - 1]]
    assert len(moves) <= 4, "held across a 30 minute cheap gap instead of toggling: " + str(moves)


def test_a_larger_thermal_mass_buys_a_deeper_coast():
    """The owner's read of the house: if the mass is bigger than the model thought,
    the same coast costs less comfort, so the search should be willing to spend it.
    Measured on a three-block day, six hours of peak coasting."""
    prices = [1.9] * 24 + [2.45] * 24 + [3.0] * 24 + [1.9] * 24
    outdoor = [4.0] * 96
    small = core.make_plan(room_c=21.7, prices=prices, outdoor=outdoor, current_step=0,
                           comfort=core.Comfort(floor=19.5),
                           plant=core.Plant(room_capacity_kwh_per_k=6.0))
    large = core.make_plan(room_c=21.7, prices=prices, outdoor=outdoor, current_step=0,
                           comfort=core.Comfort(floor=19.5),
                           plant=core.Plant(room_capacity_kwh_per_k=10.0))
    assert min(large.offsets) < min(small.offsets)
    assert large.cost < small.cost


def test_a_permanent_setback_cannot_win_through_a_big_thermal_mass():
    """A big mass makes a permanent setback look free inside a 24 h horizon: the room
    never arrives at its own equilibrium, so nothing charges for it. Raised to
    20 kWh/K the plan used to be "one step colder, all day, every day" again."""
    prices = [2.1] * 96
    outdoor = [4.0] * 96
    comfort = core.Comfort(floor=19.5)
    for capacity in (6.0, 10.0, 12.0, 20.0):
        plan = core.make_plan(room_c=21.6, prices=prices, outdoor=outdoor, current_step=0,
                              comfort=comfort,
                              plant=core.Plant(room_capacity_kwh_per_k=capacity))
        assert set(plan.offsets) == {0}, f"capacity {capacity} ratcheted to {sorted(set(plan.offsets))}"
        assert plan.tail_equilibrium >= comfort.band_low


def test_the_band_is_judged_on_where_the_plan_lives_not_on_the_transient():
    """With a time constant longer than the horizon a correct coast is still
    recovering when the horizon ends. Judging the band on that trace made every deep
    coast look like living below the band, so a flat one-step setback won instead."""
    prices = [1.9] * 24 + [2.45] * 24 + [3.0] * 24 + [1.9] * 24
    plan = core.make_plan(room_c=21.7, prices=prices, outdoor=[4.0] * 96, current_step=0,
                          comfort=core.Comfort(floor=19.5),
                          plant=core.Plant(room_capacity_kwh_per_k=10.0))
    comfort = core.Comfort(floor=19.5)
    assert plan.feasible
    assert 0 in set(plan.offsets), "the plan must return to the curve, not sit below it"
    assert min(plan.offsets) <= -4, "the peak should get the deepest step"
    assert plan.min_room < comfort.band_low, "a coast is allowed to dip while it lasts"
    assert plan.min_room >= comfort.floor


def test_the_fingerprint_describes_the_planners_real_defaults():
    """The app publishes it, so a stale pyscript context answering with an old
    module is visible as a fingerprint that does not match the code."""
    text = core.fingerprint()
    config = core.PlanConfig()
    plant = core.Plant()
    assert "cap" + str(plant.room_capacity_kwh_per_k) in text
    assert "deep" + str(len(config.expensive_steps)) in text
    assert "mildq" + str(config.moderate_quantile) in text
    assert "const" + str(len(config.constant_steps)) in text


def test_a_context_older_than_its_files_is_stale():
    """pyscript can leave a previous load's triggers running; that context holds the
    module object it imported and will happily publish, or write, an old plan."""
    assert core.is_stale(loaded_at=100.0, newest_mtime=200.0)
    assert not core.is_stale(loaded_at=200.0, newest_mtime=200.0)
    assert not core.is_stale(loaded_at=200.0, newest_mtime=200.5)
    assert not core.is_stale(loaded_at=None, newest_mtime=200.0)


def test_leaving_the_current_offset_costs_one_move():
    """Moving from where the knob actually is has to be paid for. Charging only the
    moves *inside* a schedule let a marginal price wobble flip the first offset for
    free, and the knob was written twice an hour on 2026-12-02."""
    config = core.PlanConfig()
    plant = core.Plant(room_capacity_kwh_per_k=10.0)
    comfort = core.Comfort(floor=19.5)
    actuator = core.Actuator()
    curve = core.Curve()
    length = 8
    outdoor = [4.0] * length
    prices = [1.9] * length
    flow_curve = [curve.flow(value) for value in outdoor]
    upper = [comfort.upper_limit(False)] * length
    lower = [comfort.band_low] * length
    normal = [1] * length
    target = [1] * length
    schedule = [-1] * length

    def cost_with(current):
        rooms, cost, _min_room, _normal_min = core._simulate(
            schedule, 21.5, prices, outdoor, upper, lower, normal, target,
            actuator, flow_curve, plant, comfort, config, current,
        )
        return cost

    assert cost_with(0) - cost_with(-1) == pytest.approx(config.move_penalty)
    assert cost_with(-1) < cost_with(0)


def test_an_expensive_stretch_still_moves_the_knob():
    """The charge is a move penalty, not a lock: when the peak is still ahead the
    plan holds the curve now and takes the coast when it arrives."""
    prices = [1.9] * 24 + [3.2] * 24 + [1.9] * 48
    plan = core.make_plan(room_c=21.7, prices=prices, outdoor=[4.0] * 96, current_step=0,
                          comfort=core.Comfort(floor=19.5),
                          plant=core.Plant(room_capacity_kwh_per_k=10.0))
    assert min(plan.offsets) < 0, "the peak should still be coasted"
    assert plan.first_step == 0, "but not before it is worth the move"


def test_the_knob_does_not_zig_zag_on_a_marginal_price_edge():
    """The reported symptom: the plan moving the knob, then moving it further, then
    giving it all back, for a price structure that had not changed. Replanned against
    a horizon that slides one interval at a time, which is what the real controller
    does every quarter hour.

    Under the old cost model the same fixture went 0, 0, -1, -1, -1, -1, -1, -1, -2,
    0 for a single 15 minute bump: two steps down, then a jump back. With the first
    move charged it goes down once and comes back once.
    """
    prices = [2.45] * 8 + [2.47] + [2.45] * 87
    current = 0
    steps = []
    for _ in range(10):
        plan = core.make_plan(room_c=21.7, prices=prices, outdoor=[4.0] * 96,
                              current_step=current, comfort=core.Comfort(floor=19.5),
                              plant=core.Plant(room_capacity_kwh_per_k=10.0))
        steps.append(plan.first_step)
        current = plan.first_step
        prices = prices[1:] + [prices[-1]]
    downs = sum(1 for a, b in zip(steps, steps[1:]) if b < a)
    ups = sum(1 for a, b in zip(steps, steps[1:]) if b > a)
    assert downs <= 1, "moved the knob down more than once for one price bump: " + str(steps)
    assert ups <= 1, "gave the offset back more than once: " + str(steps)


def test_the_write_clock_prefers_what_this_process_remembers():
    """The echoed write time can come back from pyscript's cache as the value from
    before the write, which made the grace window look expired three seconds after
    one and demoted the controller on its own knob movement."""
    now = 1000.0
    assert core.write_age_s(now, 995.0, "none") == pytest.approx(5.0)
    assert core.write_age_s(now, None, "990") == pytest.approx(10.0)
    assert core.write_age_s(now, None, "none") == pytest.approx(1.0e9)


def test_the_fingerprint_carries_a_revision():
    """Defaults can stay identical while the cost model changes, which is exactly
    what happened twice on 2026-12-02, so the fingerprint needs a revision of its own
    or a stale context and a fresh one look the same."""
    assert "rev" + core.CORE_REV in core.fingerprint()


def test_a_plan_may_still_be_coasting_when_the_horizon_ends():
    """On 2026-12-03 the horizon ended inside a 7 SEK morning and the deep plan ended
    on a -4 coast. The tail guard read that as leaving the knob somewhere the house
    cannot live and rejected it, so a flat one-step plan won by 12 SEK."""
    prices = [2.0] * 56 + [2.2 + 0.1 * k for k in range(40)]
    plan = core.make_plan(room_c=22.0, prices=prices, outdoor=[4.0] * 96, current_step=0,
                          comfort=core.Comfort(floor=19.5),
                          plant=core.Plant(room_capacity_kwh_per_k=10.0))
    assert plan.feasible
    assert plan.offsets[-1] < 0, "the expensive tail should be coasted: " + str(plan.offsets[-6:])
    assert min(plan.offsets) <= -2, "and coasted properly, not one step: " + str(sorted(set(plan.offsets)))

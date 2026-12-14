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


def test_plan_covers_the_horizon():
    length = 48
    plan = core.make_plan(
        room_c=21.0, prices=flat(length, 1.0), outdoor=flat(length, 0.0), current_step=0
    )
    assert len(plan.offsets) == length
    assert len(plan.room) == length + 1


def test_a_coast_starts_at_its_rung_instead_of_walking_toward_it():
    """The move limit is gone, and this is the case that retired it.

    The planner used to allow the first step at most two steps from where the knob
    sat, so a coast that began *now* arrived three writes late, with the first quarter
    of the expensive block spent at the wrong offset -- and the ladder was not free,
    each rung was another write. Where the knob is must not change what the plan
    thinks the house needs; ADR-0018.
    """
    length = 96
    prices = [4.5] * 24 + [1.0] * (length - 24)
    outdoor = [0.0] * length
    plans = []
    for current in (0, 4, 8):
        plans.append(
            core.make_plan(room_c=21.0, prices=prices, outdoor=outdoor, current_step=current)
        )
    for plan in plans:
        assert plan.first_step <= plan.hold_step - 2, (
            "the first step should be a coast, not a step toward one"
        )
    # And the jump really is bigger than the two steps the old limit allowed. Which rung
    # it lands on depends on where the knob is, because the flow lag makes a longer
    # travel slower to deliver -- that is the machine, not the limit.
    assert abs(plans[2].first_step - 8) > 2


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
    only_hold = core.PlanConfig(ladder_steps=(0,), coast_depths=(), preheat_steps=())
    baseline = core.make_plan(
        room_c=21.0, prices=prices, outdoor=outdoor, current_step=0,
        plant=plant, curve=curve, actuator=actuator, config=only_hold,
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


def test_the_mild_tier_no_longer_deflects_and_the_peak_still_coasts():
    """A single threshold at p80 ignored the climb from ~1.9 to ~2.4 at 07:00, and the
    shallow tier used to answer it by holding one step of offset for the whole ramp.

    Six days of `act` to 2026-12-10 retired that claim: the compressor ran at the same
    52% duty cycle on offset -1 as on offset 0, so 47.7 hours spent there bought
    nothing. The tier now marks the ramp -- the band applies and the target is charged,
    so the room cannot be left cool across it for free -- without deflecting into it.
    The real coast still happens where the price actually spikes.
    """
    prices = [1.9] * 24 + [2.45] * 24 + [3.0] * 24 + [1.9] * 24
    plan = core.make_plan(room_c=21.7, prices=prices, outdoor=[4.0] * 96, current_step=0,
                          comfort=core.Comfort(floor=19.5))
    depths = list(plan.offsets)
    # The tail of the ramp is inside the coast lead (ADR-0020): the plan is already at the
    # coast offset when the peak opens, which is the whole point of the lead. The ramp
    # itself is still not deflected into. The lead is read from the config so this stays
    # true if it is tuned.
    lead = int(round(core.PlanConfig().coast_lead_min / (core.PlanConfig().interval_h * 60.0)))
    assert min(depths[24:48 - lead]) == 0, (
        "a one-step tilt the house cannot feel is not worth a write"
    )
    assert min(depths[48:72]) < 0, "the peak still gets a coast"


def test_short_cheap_gaps_inside_an_expensive_block_do_not_flap_the_knob():
    prices = evening_peak_prices()
    prices[80] = 1.2
    prices[81] = 1.2
    plan = core.make_plan(room_c=21.6, prices=prices, outdoor=[4.0] * 96, current_step=0)
    moves = [k for k in range(1, len(plan.offsets)) if plan.offsets[k] != plan.offsets[k - 1]]
    assert len(moves) <= 4, "held across a 30 minute cheap gap instead of toggling: " + str(moves)


def test_the_descent_budget_is_kelvin_so_no_mass_can_spend_more_than_it():
    """ADR-0013 spent a coast out of a 7 kWh sag, so the same budget in a bigger house
    was fewer kelvin: 1.28 K at 6 kWh/K, 0.84 at 10, 0.63 at 14. Measured here on the
    same 4.5 SEK evening peak.

    ADR-0017 spends it in kelvin below the hold instead. Nothing can go deeper than the
    budget now -- the mass only decides how fast the budget is used up -- which is what
    lets a depth be chosen by the price and the comfort band rather than by the house.
    """
    prices = [1.9] * 96
    for interval in range(44, 64):
        prices[interval] = 4.5
    outdoor = [4.0] * 96
    comfort = core.Comfort(floor=19.5)
    config = core.PlanConfig()
    drops = []
    for capacity in (6.0, 10.0, 14.0):
        plan = core.make_plan(room_c=21.7, prices=prices, outdoor=outdoor, current_step=0,
                              comfort=comfort, config=config,
                              plant=core.Plant(room_capacity_kwh_per_k=capacity))
        assert plan.feasible, "capacity " + str(capacity) + " found no feasible plan"
        assert min(plan.offsets) < 0, "capacity " + str(capacity) + " did not coast at 4.5 SEK"
        drop = plan.hold_equilibrium - plan.min_room
        assert drop <= config.coast_max_drop_k + 0.05, (
            "capacity " + str(capacity) + " spent more than the budget: " + str(round(drop, 2))
        )
        drops.append(round(drop, 3))
    # Within a tenth of a kelvin: the movement charge is a fixed fee per write now, so
    # two candidate shapes that differ by 0.03 K of predicted dip can rank either way
    # without that meaning anything.
    assert drops[0] >= drops[1] - 0.1 and drops[1] >= drops[2] - 0.1, (
        "a bigger mass should spend the budget no faster: " + str(drops)
    )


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
    prices = [1.9] * 24 + [2.45] * 24 + [4.5] * 24 + [1.9] * 24
    # The descent budget is widened on purpose: at the default 2 K the coast leaves the
    # band and comes back, and this guard exists for the plans that leave it further.
    plan = core.make_plan(room_c=21.2, prices=prices, outdoor=[4.0] * 96, current_step=0,
                          comfort=core.Comfort(floor=19.5),
                          plant=core.Plant(room_capacity_kwh_per_k=10.0),
                          config=core.PlanConfig(coast_max_drop_k=6.0))
    comfort = core.Comfort(floor=19.5)
    assert plan.feasible
    assert 0 in set(plan.offsets), "the plan must return to the curve, not sit below it"
    # Three steps, not four: the ladder's shallowest rung is -2 now that -1 is measured
    # to do nothing, so the graded shape that answers a 3.0 SEK peak starts deeper.
    assert min(plan.offsets) <= -3, "the peak should get a deep step"
    assert plan.min_room < comfort.band_low, "a coast is allowed to dip while it lasts"
    assert plan.min_room >= comfort.floor


def test_the_fingerprint_describes_the_planners_real_defaults():
    """The app publishes it, so a stale pyscript context answering with an old
    module is visible as a fingerprint that does not match the code."""
    text = core.fingerprint()
    config = core.PlanConfig()
    plant = core.Plant()
    assert "cap" + str(plant.room_capacity_kwh_per_k) in text
    assert "drop" + str(config.coast_max_drop_k) in text
    assert "depth" + str(len(config.coast_depths)) in text
    assert "pre" + str(len(config.preheat_steps)) in text
    assert "mildq" + str(config.moderate_quantile) in text
    assert "ladder" + str(len(config.ladder_steps)) in text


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
    # Lag off for this one: with the lag on, the two runs also differ in how far the
    # flow setpoint travels, which is a real cost difference and not the charge under
    # test.
    config = core.PlanConfig(flow_lag_min=0.0)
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


def test_the_write_and_start_fees_draw_the_line_at_a_real_peak():
    """A round trip costs two writes and one start, so the spread has to clear it.

    Under the old per-step charge a 1.3 SEK/kWh evening still paid for a coast. At
    one fee per write plus one per reversal (ADR-0019) the round trip costs 2.50 SEK,
    and a 6 h block at 3.2 against 1.9 saves less than that -- so holding is the
    honest answer, not a bug. The line is a line, not a lock: a 4.0 SEK peak still
    coasts, and pays.
    """
    comfort = core.Comfort(floor=19.5)
    plant = core.Plant(room_capacity_kwh_per_k=10.0)
    mild = [1.9] * 24 + [3.2] * 24 + [1.9] * 48
    steep = [1.9] * 24 + [4.0] * 24 + [1.9] * 48
    flat = core.make_plan(room_c=21.7, prices=mild, outdoor=[4.0] * 96, current_step=0,
                          comfort=comfort, plant=plant)
    plan = core.make_plan(room_c=21.7, prices=steep, outdoor=[4.0] * 96, current_step=0,
                          comfort=comfort, plant=plant)
    assert min(flat.offsets) == flat.hold_step, "a 1.3 SEK spread no longer pays for a round trip"
    assert min(plan.offsets) < plan.hold_step, "a 2.1 SEK spread has to coast"
    assert plan.hold_cost - plan.cost > 1.0, "and has to pay for the fees it spends"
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


def _replay_day_1418():
    """The 2026-12-04 afternoon: a -4 coast from 14:00 that was still on -4 at 18:45,
    with the second price peak of the day inside it."""
    length = 24                       # six hours, 14:00 to 20:00
    outdoor = [1.5] * length
    prices = [5.5, 5.5, 6.2, 6.2, 6.9, 6.9, 6.9, 6.9, 6.4, 6.4, 6.3, 6.3,
              6.3, 6.3, 6.0, 6.0, 6.1, 6.1, 5.6, 5.6, 5.4, 5.4, 4.2, 4.2]
    return length, prices, outdoor


def test_a_coast_stalls_instead_of_reaching_the_offsets_equilibrium():
    """On 2026-12-04 the plan predicted the room at 21.16 C by 20:45 and the house
    stopped at 21.83 C. Without the stall the model spends a glide the machine will not
    give it, and then prices the coast as free right through a peak it is paying for.

    The fixture is thirty hours rather than the original six, because the budget is
    spent at about a quarter of a kelvin an hour and the last of it slower still: in
    six hours the room is still on its way down, which measures the glide and not the
    floor. A 3 K budget (ADR-0019) needs the longer run.
    """
    plant, curve, actuator = core.Plant(), core.Curve(), core.Actuator()
    comfort, config = core.Comfort(), core.PlanConfig()
    length = 120
    outdoor = [1.5] * length
    prices = [6.4] * length
    flow_curve = [curve.flow(value) for value in outdoor]
    upper = [comfort.upper_limit(False)] * length
    lower = [comfort.floor] * length
    normal = [0] * length
    target = [0] * length
    hold = core.hold_step_model(comfort.target_c, 1.5, actuator, curve, plant)
    coast_floor = (
        plant.equilibrium_room(curve.flow(1.5) + actuator.flow_shift(hold), 1.5)
        - config.coast_max_drop_k
    )
    rooms, cost, min_room, _normal_min = core._simulate(
        [-4] * length, 22.4, prices, outdoor, upper, lower, normal, target,
        actuator, flow_curve, plant, comfort, config, -4,
        [coast_floor] * length,
    )
    assert min_room == pytest.approx(coast_floor, abs=0.25), (
        "a flat -4 should stall at the hold less the descent budget, got "
        + str(round(min_room, 2))
    )
    # Above the offset's own equilibrium, which is where the radiator law goes -- by a
    # kelvin rather than two now that the budget is 3 K (ADR-0019).
    assert min_room > plant.equilibrium_room(curve.flow(1.5) + actuator.flow_shift(-4), 1.5) + 1.0, (
        "and above the offset's own equilibrium, which is where the radiator law goes"
    )


def test_the_hours_the_machine_holds_cost_what_those_hours_cost():
    """The stall is not free: the pump runs to hold the room and pays the price of the
    interval it happens to fall in. Moving the same stall into a dearer stretch has to
    make the identical coast dear, or the planner cannot choose when to spend it."""
    plant, curve, actuator = core.Plant(), core.Curve(), core.Actuator()
    comfort, config = core.Comfort(), core.PlanConfig()
    length = 16
    outdoor = [1.5] * length
    flow_curve = [curve.flow(value) for value in outdoor]
    upper = [comfort.upper_limit(False)] * length
    lower = [comfort.floor] * length
    normal = [0] * length
    target = [0] * length

    def cost_with(prices):
        return core._simulate(
            [-4] * length, 22.4, prices, outdoor, upper, lower, normal, target,
            actuator, flow_curve, plant, comfort, config, -4,
        )[1]

    cheap_tail = [2.0] * 4 + [2.0] * 12
    dear_tail = [2.0] * 4 + [9.0] * 12
    assert cost_with(dear_tail) > cost_with(cheap_tail) + 1.0


def test_the_sag_is_spent_on_the_peak_and_not_before_it():
    """The rebound changes what a coast is *for*. If the room only gives half a kelvin,
    the coast is a fixed budget and where it is spent is the decision: a plan that
    starts a four hour coast too early spends the budget before the peak and then has
    the pump holding the room, at the peak's price, which is what happened on
    2026-12-04 between 15:23 and 16:19."""
    plant = core.Plant()
    comfort, config = core.Comfort(floor=19.5), core.PlanConfig()
    length, prices, outdoor = _replay_day_1418()
    plan = core.make_plan(room_c=22.4, prices=prices, outdoor=outdoor, current_step=0,
                          comfort=comfort, plant=plant, config=config)
    assert plan.feasible
    peak = [k for k in range(length) if prices[k] == max(prices)]
    deepest = min(plan.offsets)
    assert deepest < 0, "the peak should be coasted at all: " + str(plan.offsets)
    spent = [k for k in range(length) if plan.offsets[k] == deepest]
    assert set(spent) & set(peak), (
        "the deepest offset " + str(deepest) + " lands on "
        + str(spent) + ", clear of the peak " + str(peak)
    )


def test_a_cheap_hour_buys_the_coast_that_follows_it():
    """The trade the controller exists for, and the one the first cut of the sag threw
    away by measuring the floor from wherever the plan started: on a 1.0/8.0/1.2 SEK day
    the search never preheated at all, because a kelvin of preheat bought no extra
    coast. Anchored on the machine's own hold, +4 before the peak buys kelvin for
    kelvin, and the plan empties the peak instead of tipping a step or two into it."""
    prices = [1.0] * 24 + [8.0] * 24 + [1.2] * 24 + [2.0] * 24
    outdoor = [1.5] * 96
    plan = core.make_plan(room_c=21.0, prices=prices, outdoor=outdoor, current_step=0,
                          comfort=core.Comfort(floor=19.5), plant=core.Plant(),
                          config=core.PlanConfig())
    assert plan.feasible
    preheat = plan.offsets[:24]
    peak = plan.offsets[24:48]
    assert max(preheat) > 0, "the cheap hours should be used to preheat: " + str(sorted(set(preheat)))
    # 0.6 K rather than 0.8: the preheat is delivered through the flow lag (ADR-0020), so
    # part of the commanded +4 is still arriving when the peak opens.
    assert max(plan.room) > 21.0 + 0.6, (
        "preheating has to move the room, not just the knob: peak " + str(round(max(plan.room), 2))
    )
    assert sum(1 for step in peak if step <= -2) > 12, (
        "the peak should be coasted hard: " + str(sorted(set(peak)))
    )
    assert min(peak) <= -4, "and to the bottom of the ladder: " + str(sorted(set(peak)))


def test_a_plan_that_stays_put_costs_exactly_what_holding_costs():
    """``hold_cost`` is the price of leaving the knob where it is, so on a flat day it
    has to be the plan's own cost to the last decimal -- otherwise the policy's
    anti-flap gate is comparing two numbers from different accounting."""
    plan = core.make_plan(room_c=21.6, prices=[2.1] * 96, outdoor=[4.0] * 96, current_step=0)
    assert set(plan.offsets) == {0}
    assert plan.hold_cost == plan.cost


def test_a_coast_is_cheaper_than_holding_the_knob_by_more_than_a_write_costs():
    """The gate's whole premise: when a real coast is available the plan beats holding
    by something an order of magnitude above the 1 SEK floor, so the floor only ever
    catches the writes that buy nothing."""
    plan = core.make_plan(room_c=21.6, prices=evening_peak_prices(), outdoor=[4.0] * 96,
                          current_step=0)
    assert min(plan.offsets) < 0
    assert plan.hold_cost - plan.cost > 5.0


def test_a_write_costs_the_same_whatever_the_distance():
    """The knob is one absolute placement, so a 7-step write is not seven writes."""
    config = core.PlanConfig()
    near, _ = core.movement_cost(config, 0, 0, 1)
    far, _ = core.movement_cost(config, 0, 0, 7)
    assert near == far == config.move_penalty


def test_reversing_direction_pays_the_start_fee_on_top():
    """A coast is down and back up, and coming back up is what starts the compressor."""
    config = core.PlanConfig()
    down, direction = core.movement_cost(config, 0, 0, -6)
    assert down == config.move_penalty and direction == -1
    further, direction = core.movement_cost(config, -6, direction, -8)
    assert further == config.move_penalty, "continuing the same way is not a start"
    back, _ = core.movement_cost(config, -8, direction, -3)
    assert back == config.move_penalty + config.start_penalty


def test_standing_still_is_free():
    config = core.PlanConfig()
    charge, direction = core.movement_cost(config, -3, -1, -3)
    assert charge == 0.0 and direction == -1, "re-commanding the offset costs nothing"
    # With nothing on the knob there is nothing to leave, so the first interval of a
    # schedule is charged only when `current_step` says where the knob is.
    assert core.movement_cost(config, None, 0, -7) == (0.0, 0)


def test_a_huge_start_fee_vetoes_coasting():
    """The fee is a policy knob, so it has to be able to say no -- and to be turned
    back down again. At 10 SEK per reversal a round trip is 12 SEK of fees against a
    4 SEK peak, and the plan sits still."""
    prices = [1.9] * 24 + [4.5] * 24 + [1.9] * 48
    comfort = core.Comfort(floor=19.5)
    plant = core.Plant(room_capacity_kwh_per_k=10.0)
    for fee, coasts in ((0.5, True), (10.0, False)):
        plan = core.make_plan(room_c=21.7, prices=prices, outdoor=[4.0] * 96, current_step=0,
                             comfort=comfort, plant=plant,
                             config=core.PlanConfig(start_penalty=fee))
        assert (min(plan.offsets) < plan.hold_step) is coasts, "fee " + str(fee)


def test_the_flow_setpoint_walks_instead_of_jumping():
    """The knob is a target, not an actuator: the heat arrives later (ADR-0020)."""
    actuator = core.Actuator()
    config = core.PlanConfig(flow_lag_min=45.0)
    target = actuator.flow_shift(-6)
    first = core.lagged_shift(config, 0.0, -6, actuator)
    assert 0.0 < abs(first) < abs(target) * 0.5, "one interval delivers about a third"
    walk = 0.0
    for _ in range(3):
        walk = core.lagged_shift(config, walk, -6, actuator)
    assert abs(walk) > abs(target) * 0.6, "after the lag's own hour most of it has arrived"
    assert abs(walk) < abs(target), "and it never overshoots"
    assert core.lagged_shift(core.PlanConfig(flow_lag_min=0.0), 0.0, -6, actuator) == target


def test_the_coast_mask_reaches_back_before_the_price_does():
    """The lead is on the leading edge only: coming back early would buy expensive heat."""
    config = core.PlanConfig(coast_lead_min=30.0)          # two intervals
    mask = [0, 0, 0, 1, 1, 0, 0]
    assert core.coast_mask_for(mask, config) == [0, 1, 1, 1, 1, 0, 0]
    assert core.coast_mask_for([0] * 7, config) == [0] * 7
    assert core.coast_mask_for(mask, core.PlanConfig(coast_lead_min=0.0)) == mask


def test_the_plan_starts_the_coast_before_the_expensive_block_opens():
    """The owner's objection, as a test.

    The saving arrives one lag after the write, so a plan that coasts from the block's
    first expensive interval spends the first part of that interval at hold prices. With
    the lead the coast is already in place when the price rises -- and with the lead
    switched off it is not, which is what makes this a test of the lead rather than of
    the prices.
    """
    prices = [1.9] * 24 + [6.0] * 24 + [1.9] * 48
    outdoor = [4.0] * 96
    comfort = core.Comfort(floor=19.5)
    plant = core.Plant()
    leashed = core.make_plan(room_c=21.5, prices=prices, outdoor=outdoor, current_step=0,
                             comfort=comfort, plant=plant,
                             config=core.PlanConfig(coast_lead_min=45.0))
    late = core.make_plan(room_c=21.5, prices=prices, outdoor=outdoor, current_step=0,
                          comfort=comfort, plant=plant,
                          config=core.PlanConfig(coast_lead_min=0.0))
    assert min(leashed.offsets[22:24]) < 0, "the coast should start before the block"
    assert min(late.offsets[22:24]) == 0, "without a lead it cannot"
    assert min(leashed.offsets[24:48]) < 0 and min(late.offsets[24:48]) < 0

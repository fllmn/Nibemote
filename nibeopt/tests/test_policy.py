"""The policy: what may be written, and what a hold means."""

import nibeopt_core as core


def plan_stub(**overrides):
    defaults = dict(
        offsets=(2,),
        room=(21.0, 21.2),
        cost=1.0,
        feasible=True,
        min_room=21.1,
        first_step=2,
        notes=(),
    )
    defaults.update(overrides)
    return core.Plan(**defaults)


def test_off_and_shadow_never_write():
    assert core.decide(plan=plan_stub(), health=core.Health(mode=core.MODE_OFF)).write is False
    shadow = core.decide(plan=plan_stub(), health=core.Health(mode=core.MODE_SHADOW))
    assert shadow.write is False
    assert shadow.reason == "mode_shadow"
    advised = core.decide(plan=plan_stub(), health=core.Health(mode=core.MODE_ADVISE))
    assert advised.write is False
    assert advised.reason == "mode_advise"


def test_act_writes_the_first_offset():
    decision = core.decide(plan=plan_stub(), health=core.Health(mode=core.MODE_ACT))
    assert decision.write is True
    assert decision.step == 2
    assert decision.reason == "write"


def test_repeating_the_current_offset_is_not_a_write():
    decision = core.decide(
        plan=plan_stub(first_step=2),
        health=core.Health(mode=core.MODE_ACT, last_step=2, observed_reading=core.Actuator().reading(2)),
    )
    assert decision.write is False
    assert decision.reason == "unchanged"
    assert decision.step == 2


def test_stale_room_data_holds():
    decision = core.decide(
        plan=plan_stub(), health=core.Health(mode=core.MODE_ACT, room_age_s=4000)
    )
    assert decision.write is False
    assert decision.reason == "stale_room"


def test_incomplete_prices_hold():
    decision = core.decide(
        plan=plan_stub(), health=core.Health(mode=core.MODE_ACT, price_coverage_h=3.0)
    )
    assert decision.write is False
    assert decision.reason == "prices_incomplete"


def test_a_panel_that_is_not_showing_a_main_screen_holds():
    decision = core.decide(
        plan=plan_stub(), health=core.Health(mode=core.MODE_ACT, main_screen=False)
    )
    assert decision.write is False
    assert decision.reason == "setting_screen"


def test_a_disarmed_bridge_holds():
    decision = core.decide(
        plan=plan_stub(), health=core.Health(mode=core.MODE_ACT, emulating=False)
    )
    assert decision.write is False
    assert decision.reason == "emulation_off"


def test_a_foreign_write_demotes_instead_of_fighting():
    decision = core.decide(
        plan=plan_stub(first_step=3),
        health=core.Health(
            mode=core.MODE_ACT, last_step=2, observed_reading=133,
            override_strikes=core.PolicyConfig().override_strikes,
        ),
    )
    assert decision.write is False
    assert decision.reason == "manual_override"
    assert decision.demote is True
    assert decision.advisories


def test_an_infeasible_plan_falls_back_to_the_warmest_offset():
    decision = core.decide(
        plan=plan_stub(feasible=False, first_step=-5, min_room=19.4),
        health=core.Health(mode=core.MODE_ACT),
    )
    assert decision.write is True
    assert decision.step == core.Actuator().max_step()
    assert decision.reason == "write"
    assert decision.advisories


def test_the_origin_is_the_command_when_there_is_one():
    actuator = core.Actuator()
    assert core.origin_step(actuator, 3, "77") == 3


def test_a_fresh_install_starts_the_move_limit_from_the_knob_echo():
    actuator = core.Actuator()
    assert core.origin_step(actuator, None, "77") == -4
    assert core.origin_step(actuator, None, None) == 0
    assert core.origin_step(actuator, None, "unknown") == 0


def test_the_echo_of_our_own_write_does_not_count_as_a_foreign_write():
    """Measured on the pump: after writing offset 0 the knob number still read 144
    for about three seconds, and the readback loop demoted a working act mode to
    shadow on its own first write."""
    actuator = core.Actuator()
    decision = core.decide(
        plan=plan_stub(first_step=0),
        health=core.Health(
            mode=core.MODE_ACT,
            last_step=0,
            observed_reading=float(actuator.reading(1)),
            since_write_s=3.0,
        ),
        actuator=actuator,
    )
    assert decision.demote is False
    assert decision.reason == "unchanged"


def test_a_disagreeing_echo_after_the_grace_window_is_a_foreign_write():
    actuator = core.Actuator()
    decision = core.decide(
        plan=plan_stub(first_step=0),
        health=core.Health(
            mode=core.MODE_ACT,
            last_step=0,
            observed_reading=float(actuator.reading(1)),
            since_write_s=core.PolicyConfig().echo_grace_s + 1.0,
            override_strikes=core.PolicyConfig().override_strikes,
        ),
        actuator=actuator,
    )
    assert decision.demote is True
    assert decision.reason == "manual_override"


def test_one_disagreeing_reading_is_not_enough_to_demote():
    """The panel takes a few seconds to apply a placement, and a second context can
    evaluate inside that window. On 2026-12-03 that demoted the controller three
    seconds after its own successful write, twice, and read as the mode resetting
    itself."""
    actuator = core.Actuator()
    config = core.PolicyConfig()
    strikes = 1
    decision = core.decide(
        plan=plan_stub(first_step=0),
        health=core.Health(
            mode=core.MODE_ACT,
            last_step=0,
            observed_reading=float(actuator.reading(1)),
            since_write_s=config.echo_grace_s + 1.0,
            override_strikes=strikes,
        ),
        actuator=actuator,
    )
    assert decision.demote is False
    assert strikes < config.override_strikes


def test_the_grace_window_still_shields_our_own_write():
    actuator = core.Actuator()
    grace = core.PolicyConfig().echo_grace_s
    assert core.echo_disagrees(actuator, 0, float(actuator.reading(1)), 3.0, grace) is False
    assert core.echo_disagrees(actuator, 0, float(actuator.reading(1)), grace + 1.0, grace) is True
    assert core.echo_disagrees(actuator, 0, float(actuator.reading(0)), grace + 1.0, grace) is False
    assert core.echo_disagrees(actuator, None, 144.0, grace + 1.0, grace) is False


def test_a_single_step_off_the_curve_is_not_written():
    """Measured over six days of `act` to 2026-12-10: the compressor ran at the same
    52% duty cycle on offset -1 as on offset 0, so one step of deflection bought
    nothing and every write spent on it was a write for nothing."""
    for target in (-1, 1):
        decision = core.decide(
            plan=plan_stub(first_step=target),
            health=core.Health(mode=core.MODE_ACT, last_step=0),
        )
        assert decision.write is False
        assert decision.reason == "one_step"
        assert decision.step == target


def test_a_return_toward_the_curve_is_never_blocked():
    """Releasing a setback is the safe direction: the plan has stopped wanting it, and
    a dwell timer must not leave the house cold because a write was made recently."""
    decision = core.decide(
        plan=plan_stub(first_step=0, hold_cost=1.2),
        health=core.Health(mode=core.MODE_ACT, last_step=-2, since_write_s=60.0),
    )
    assert decision.write is True


def test_a_new_coast_inside_the_dwell_needs_a_material_gain():
    """Twelve of the fifty-two writes in the six-day window came within a quarter hour
    of the previous one. Inside the dwell the plan has to beat staying put."""
    thin = core.decide(
        plan=plan_stub(first_step=-4, hold_cost=1.2),
        health=core.Health(mode=core.MODE_ACT, last_step=0, since_write_s=600.0),
    )
    assert thin.write is False
    assert thin.reason == "immaterial"
    assert "0.2 SEK" in thin.advisories[0]

    worth_it = core.decide(
        plan=plan_stub(first_step=-4, hold_cost=4.5),
        health=core.Health(mode=core.MODE_ACT, last_step=0, since_write_s=600.0),
    )
    assert worth_it.write is True


def test_outside_the_dwell_a_thin_gain_is_still_written():
    """The gate is about flapping, not about being timid: once the dwell has passed a
    change is allowed to be barely worth it."""
    decision = core.decide(
        plan=plan_stub(first_step=-4, hold_cost=1.2),
        health=core.Health(mode=core.MODE_ACT, last_step=0, since_write_s=7200.0),
    )
    assert decision.write is True


def test_an_unpriced_plan_is_not_gated_on_gain():
    """A Plan built without ``hold_cost`` (a caller that only wants the policy for its
    mode checks) must not have every write suppressed."""
    decision = core.decide(
        plan=plan_stub(first_step=-4),
        health=core.Health(mode=core.MODE_ACT, last_step=0, since_write_s=600.0),
    )
    assert decision.write is True


def test_a_probe_cannot_write_where_the_mode_forbids_it():
    """`shadow` writes nothing, with no asterisk.

    A probe deliberately outranks the plan -- it exists to hold one offset long enough
    to measure it -- but it used to outrank the *mode* too, so a probe left running
    kept writing after the owner turned the controller down. The mode wins; the app
    drops the probe when it refuses.
    """
    assert core.probe_decision(None, core.MODE_ACT, 0) is None
    for mode in (core.MODE_OFF, core.MODE_SHADOW, core.MODE_ADVISE):
        assert core.probe_decision(-7, mode, 0) is None, mode + " must not write"
    decision = core.probe_decision(-7, core.MODE_ACT, 0)
    assert decision.write and decision.step == -7 and decision.reason == "probe"
    # Re-commanding the offset the knob already holds is not a write.
    assert core.probe_decision(-7, core.MODE_ACT, -7).write is False

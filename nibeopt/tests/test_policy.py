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
        health=core.Health(mode=core.MODE_ACT, last_step=2, observed_reading=133),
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
        ),
        actuator=actuator,
    )
    assert decision.demote is True
    assert decision.reason == "manual_override"

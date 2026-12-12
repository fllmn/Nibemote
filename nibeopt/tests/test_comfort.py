"""The owner's three temperatures, turned into a geometry the planner can hold.

The numbers come off sliders, so the tests are about two things: that the defaults
still mean exactly the band the code used to hard-code, and that a pair of sliders
which disagree leaves a usable plan rather than an exception or a house with no
heat at all.
"""

import nibeopt_core as core


def test_the_defaults_are_the_geometry_that_used_to_be_hard_coded():
    comfort = core.comfort_from_limits(21.5, 19.5, 22.5)
    assert comfort.floor == 19.5
    assert comfort.band_low == 20.5
    assert comfort.band_high == 22.5
    assert comfort.target_c == 21.5
    # The preheat allowance still sits on top of the ceiling the owner set.
    assert comfort.upper_limit(False) == 22.5
    assert comfort.upper_limit(True) == 23.5


def test_the_sliders_are_the_geometry_and_nothing_else_is():
    # floor 18, target 20: the band's bottom is the midpoint, and the ceiling is the
    # ceiling. A coast may reach 18; normal operation may not go below 19.
    comfort = core.comfort_from_limits(20.0, 18.0, 23.0)
    assert comfort.floor == 18.0
    assert comfort.band_low == 19.0
    assert comfort.band_high == 23.0
    assert comfort.target_c == 20.0


def test_moving_the_target_moves_the_band_with_it():
    cool = core.comfort_from_limits(20.0, 19.5, 22.5)
    warm = core.comfort_from_limits(22.0, 19.5, 22.5)
    assert warm.band_low > cool.band_low
    assert warm.floor == cool.floor
    assert warm.band_high == cool.band_high


def test_a_target_under_the_floor_is_lifted_to_a_band():
    # A coast would be meaningless if the target sat under the floor, and the band
    # would be inverted. The floor wins; the target is lifted above it.
    comfort = core.comfort_from_limits(17.0, 19.5, 22.5)
    assert comfort.target_c > comfort.floor
    assert comfort.band_low > comfort.floor


def test_a_target_above_the_ceiling_is_dropped_inside_it():
    comfort = core.comfort_from_limits(24.0, 19.5, 22.5)
    assert comfort.target_c < comfort.band_high
    assert comfort.band_high == 22.5


def test_a_ceiling_under_the_floor_is_pushed_up_rather_than_inverted():
    comfort = core.comfort_from_limits(21.0, 22.0, 20.0)
    assert comfort.band_high > comfort.floor
    assert comfort.band_low > comfort.floor
    assert comfort.band_low < comfort.band_high
    assert comfort.floor < comfort.target_c < comfort.band_high


def test_the_absolute_bounds_catch_a_mistyped_slider():
    cold = core.comfort_from_limits(21.5, 2.0, 22.5)
    assert cold.floor == core.LIMIT_MIN_C
    hot = core.comfort_from_limits(30.0, 19.5, 45.0)
    assert hot.band_high == core.LIMIT_MAX_C
    assert hot.target_c <= core.LIMIT_MAX_C


def test_the_weights_and_the_preheat_allowance_come_from_the_base():
    base = core.Comfort(preheat_allowance=0.5, weight_target=2.0, weight_band=7.0)
    comfort = core.comfort_from_limits(21.0, 19.0, 23.0, base=base)
    assert comfort.preheat_allowance == 0.5
    assert comfort.weight_target == 2.0
    assert comfort.weight_band == 7.0
    assert comfort.upper_limit(True) == 23.5
    assert comfort.preheat_price_percentile == base.preheat_price_percentile

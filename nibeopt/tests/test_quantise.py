"""The knob: reachable range, reading arithmetic, calibration fit.

The constants here are not derived, they are measured on the machine
(2026-12-01): walking menu 2.2 with known encoder readings and reading the
resulting offset off the panel. `test_matches_the_measured_pump` is that
measurement turned into a test.
"""

import pytest

import nibeopt_core as core


def test_default_range_is_the_pumps_full_range():
    actuator = core.Actuator()
    assert (actuator.min_step(), actuator.max_step()) == (-10, 10)
    assert len(actuator.steps()) == 21


def test_reading_arithmetic_matches_the_measurement():
    actuator = core.Actuator()
    assert actuator.reading(0) == 128
    assert actuator.reading(-4) == 77
    assert actuator.reading(-10) == 0
    assert actuator.reading(10) == 255


def test_intermediate_offsets_land_on_rounded_counts():
    # 12.75 counts per step means only every fourth offset is an integer reading.
    actuator = core.Actuator()
    assert actuator.reading(-3) == 90  # ideal 89.75
    assert actuator.reading(2) == 154  # ideal 153.5
    assert actuator.reading(1) == 141  # ideal 140.75


def test_step_for_reading_rounds_like_the_pump():
    actuator = core.Actuator()
    assert actuator.step_for_reading(77) == -4
    assert actuator.step_for_reading(128) == 0
    assert actuator.step_for_reading(133) == 0
    assert actuator.step_for_reading(141) == 1


def test_matches_the_measured_pump():
    """Every pair read off menu 2.2 on 2026-12-01."""
    actuator = core.Actuator()
    measured = {0: -10, 77: -4, 84: -3, 105: -2, 119: -1, 126: 0, 133: 0, 255: 10}
    for reading, offset in measured.items():
        assert actuator.step_for_reading(reading) == offset, f"reading {reading}"


def test_offsets_beyond_the_encoder_are_not_reachable():
    actuator = core.Actuator()
    assert not actuator.reachable(-11)
    assert not actuator.reachable(11)
    with pytest.raises(ValueError):
        actuator.reading(-11)
    with pytest.raises(ValueError):
        actuator.reading(11)


def test_clamp_finds_the_nearest_reachable_offset():
    actuator = core.Actuator()
    assert actuator.clamp(-99) == -10
    assert actuator.clamp(99) == 10
    assert actuator.clamp(0.4) == 0


def test_flow_shift_is_one_step_worth_of_k():
    assert core.Actuator().flow_shift(1) == pytest.approx(1.9)
    assert core.Actuator().flow_shift(-4) == pytest.approx(-7.6)


def test_a_base_off_the_middle_loses_an_end():
    # Saturation plus rounding: base 100 can still reach +10 but only -8.
    off_centre = core.Actuator(base=100.0)
    assert off_centre.max_step() == 10
    assert off_centre.min_step() == -8


def test_fit_calibration_recovers_known_geometry():
    truth = core.Actuator(base=129.0, readings_per_step=13.0)
    samples = [(truth.reading(step), step) for step in (-6, -3, 0, 4, 7)]
    fit = core.fit_calibration(samples)
    assert fit.base == pytest.approx(129.0, abs=0.05)
    assert fit.readings_per_step == pytest.approx(13.0, abs=0.02)
    assert all(abs(residual) < 0.6 for residual in fit.residuals)
    assert fit.actuator().steps() == truth.steps()


def test_fit_calibration_predicts_the_measured_pump():
    """Few rounded samples leave base and counts-per-step correlated, so the
    fit is judged on prediction and range, not on recovering one pair of
    numbers: several geometries reproduce every reading."""
    measured = [(0, -10), (77, -4), (105, -2), (119, -1), (255, 10)]
    samples = [(reading, offset) for reading, offset in measured]
    fit = core.fit_calibration(samples)
    fitted = fit.actuator()
    for reading, offset in samples:
        assert fitted.step_for_reading(reading) == offset, f"reading {reading}"
    assert (fitted.min_step(), fitted.max_step()) == (-10, 10)
    # Residuals are bounded by half a rounding cell (6.4 counts), not by noise
    # of a fraction of a count: the display only ever shows whole offsets.
    assert all(abs(residual) <= core.READINGS_PER_STEP / 2 for residual in fit.residuals)


def test_fit_calibration_rejects_samples_that_cannot_define_a_slope():
    with pytest.raises(ValueError):
        core.fit_calibration([(133, 0)])
    with pytest.raises(ValueError):
        core.fit_calibration([(133, 0), (147, 0)])

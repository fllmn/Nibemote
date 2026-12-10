"""The arbitrage: did the knob actually buy cheap hours.

The whole controller exists to move compressor runtime out of expensive intervals, and
the offset itself cannot show whether that happened: over six days of `act` to
2026-12-10 the knob was written 52 times, spent 117 of 138 hours on two offsets, and
the runtime-weighted price came out at 2.72 SEK/kWh against a plain mean of 2.72. These
tests pin the arithmetic that produced that number, so the next measurement means
something.
"""

import nibeopt_core as core


def test_runtime_is_counted_only_while_the_compressor_runs():
    acc = core.Arbitrage()
    acc = core.attribute(acc, price=1.0, minutes=60.0, running=True)
    acc = core.attribute(acc, price=3.0, minutes=60.0, running=False)
    assert acc.run_min == 60.0
    assert acc.run_price_min == 60.0
    assert acc.clock_min == 120.0
    assert acc.clock_price_min == 60.0 + 180.0


def test_an_hour_of_running_in_the_cheap_half_is_worth_two_kronor():
    """One hour of clock at 1.0 and one at 3.0 is a 2.0 mean; the compressor ran only
    through the cheap one, so it bought a krona per kWh over one hour at 2 kW."""
    acc = core.Arbitrage()
    acc = core.attribute(acc, price=1.0, minutes=60.0, running=True)
    acc = core.attribute(acc, price=3.0, minutes=60.0, running=False)
    report = core.summarise(acc, electric_kw=2.0)
    assert report["mean_price"] == 2.0
    assert report["runtime_price"] == 1.0
    assert report["arbitrage"] == 1.0
    assert report["saving_sek"] == 2.0
    assert report["run_h"] == 1.0


def test_a_flat_duty_cycle_is_no_arbitrage():
    """The measured six days: runtime priced exactly like the clock. That is what a
    controller that moves the knob without moving the pump looks like."""
    acc = core.Arbitrage()
    for hour in range(139):
        acc = core.attribute(acc, price=2.72, minutes=60.0, running=True)
        acc = core.attribute(acc, price=2.72, minutes=0.0, running=False)
    # Equal hours at a spread of prices, with runtime in proportion, is zero arbitrage.
    for price in (1.0, 4.44):
        acc = core.attribute(acc, price=price, minutes=60.0, running=False)
    acc = core.attribute(acc, price=4.44, minutes=60.0, running=True)
    acc = core.attribute(acc, price=1.0, minutes=60.0, running=True)
    report = core.summarise(acc)
    assert report["arbitrage"] == 0.0


def test_a_broken_price_costs_coverage_not_the_ratio():
    """Half an hour with no usable price must not be counted as free electricity: the
    clock advances, the price sums do not, and the ratio of what was priced stands."""
    acc = core.Arbitrage()
    acc = core.attribute(acc, price=2.0, minutes=60.0, running=True)
    acc = core.attribute(acc, price=None, minutes=60.0, running=True)
    assert acc.run_min == 60.0
    assert acc.run_price_min == 120.0
    assert acc.clock_min == 60.0
    assert acc.skipped_min == 60.0
    report = core.summarise(acc)
    assert report["runtime_price"] == 2.0
    assert report["arbitrage"] == 0.0
    assert report["skipped_h"] == 1.0


def test_too_little_runtime_is_not_reported_as_an_arbitrage():
    """A quarter of an hour that fell in a cheap interval would print 4 SEK/kWh and
    teach the owner to ignore the number."""
    acc = core.Arbitrage()
    acc = core.attribute(acc, price=1.0, minutes=15.0, running=True)
    acc = core.attribute(acc, price=3.0, minutes=45.0, running=False)
    report = core.summarise(acc)
    assert report["arbitrage"] is None
    assert report["mean_price"] == 2.5
    assert "15 min" in report["note"]


def test_an_empty_accumulator_reports_nothing_rather_than_dividing_by_zero():
    report = core.summarise(core.Arbitrage())
    assert report["arbitrage"] is None
    assert report["note"] == "no time recorded yet"


def test_the_accumulator_survives_a_restart():
    acc = core.Arbitrage(run_min=125.5, run_price_min=310.125, clock_min=1440.0,
                         clock_price_min=3900.0, skipped_min=15.0)
    back = core.unpack_arbitrage(core.pack_arbitrage(acc))
    assert back == acc


def test_an_unreadable_accumulator_starts_a_fresh_day():
    for junk in (None, "", "none", "1|2|3", "a|b|c|d"):
        assert core.unpack_arbitrage(junk) == core.Arbitrage()

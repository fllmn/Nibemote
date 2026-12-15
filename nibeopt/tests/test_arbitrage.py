"""The arbitrage: did the knob actually buy cheap hours.

The whole controller exists to move compressor runtime out of expensive intervals, and
the offset itself cannot show whether that happened: over six days of `act` to
2026-12-10 the knob was written 52 times, spent 117 of 138 hours on two offsets, and
the runtime-weighted price came out at 2.72 SEK/kWh against a plain mean of 2.72. These
tests pin the arithmetic that produced that number, so the next measurement means
something.
"""

import pytest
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


def test_a_rolling_window_prunes_and_clamps_a_straddling_stretch():
    now = 1_000_000.0
    rows = [
        [now - 30 * 3600, 1.0, 60.0, True],     # entirely before the window
        [now - 23 * 3600, 2.0, 60.0, True],     # inside
        [now - 24 * 3600 + 900, 3.0, 60.0, True],  # straddles the edge: 15 min inside
    ]
    kept = core.prune_stretches(rows, now, 24.0)
    assert len(kept) == 2
    assert kept[1][2] == pytest.approx(15.0), "only the part inside the window counts"


def test_the_rolling_report_prices_runtime_against_the_window_mean():
    now = 2_000_000.0
    rows = [
        [now - 4 * 3600, 1.0, 60.0, True],    # ran at 1.0
        [now - 3 * 3600, 3.0, 60.0, False],   # idle at 3.0
    ]
    report = core.rolling_arbitrage(rows, now, hours=24.0, electric_kw=2.0)
    assert report["mean_price"] == pytest.approx(2.0)
    assert report["runtime_price"] == pytest.approx(1.0)
    assert report["arbitrage"] == pytest.approx(1.0)
    assert report["run_h"] == pytest.approx(1.0)
    assert report["saving_sek"] == pytest.approx(2.0)


def test_the_headroom_is_the_same_runtime_spent_in_the_cheapest_intervals():
    now = 3_000_000.0
    rows = [
        [now - 2 * 3600, 4.0, 60.0, True],
        [now - 1 * 3600, 2.0, 60.0, False],
    ]
    report = core.rolling_arbitrage(rows, now, hours=24.0, electric_kw=1.0)
    assert report["mean_price"] == pytest.approx(3.0)
    assert report["runtime_price"] == pytest.approx(4.0)
    assert report["arbitrage"] == pytest.approx(-1.0), "running in the dear hour is a loss"
    # an hour of runtime could have been had at the cheapest grid price instead
    assert report["headroom_price"] is not None
    assert report["headroom_price"] < report["runtime_price"]


def test_the_series_is_one_row_per_interval_and_carries_the_run_fraction():
    now = 4_000_000.0
    # the last hour of a two-hour window, so the first slots have no accrual
    rows = [[now, 2.5, 60.0, True]]
    series = core.arbitrage_grid(rows, now, hours=2.0, interval_min=15.0)
    # snapped to the quarter hour, so a window that does not begin on the boundary keeps
    # the partial slot at its start: 8 full slots plus that one
    assert len(series) == 9
    assert series[0][1] is None, "the part of the window with no accrual yet"
    assert series[-1][1] == pytest.approx(2.5)
    assert series[-1][2] == pytest.approx(1.0)
    assert series[0][2] == 0.0
    assert series[0][0] % 900_000 == 0, "the grid lands on the quarter hour"


def test_the_grid_holds_the_whole_window_and_nothing_older():
    """Nothing older than the window and nothing missing inside it: the first slot starts
    before the window's edge (it is snapped) but never ends before it."""
    now = 1_500_000.0
    series = core.arbitrage_grid([], now, hours=1.0, interval_min=15.0)
    window_start = now - 3600.0
    assert series[0][0] / 1000.0 < window_start
    assert series[0][0] / 1000.0 + 900.0 > window_start
    assert abs(now - series[-1][0] / 1000.0) < 900.0, "the last slot contains now"


def test_banking_a_stretch_appends_it_and_trims_the_ledger():
    """The ledger is a list of rows in a file, so the append and the trim have to happen
    together: appended without trimming it grows forever, trimmed without the append the
    stretch that just ended is lost."""
    now = 5_000_000.0
    rows = [[now - 40 * 3600, 1.0, 60.0, True]]     # older than the window plus slack
    rows = core.append_stretch(rows, now, 2.5, 15.0, True, hours=26.0)
    assert len(rows) == 1, "the ancient row is outside 26 h"
    assert rows[-1][0] == now
    assert rows[-1][1] == 2.5
    assert rows[-1][2] == 15.0
    assert rows[-1][3] is True


def test_a_stretch_with_no_minutes_is_not_a_row():
    now = 6_000_000.0
    rows = core.append_stretch([[now - 60.0, 2.0, 1.0, False]], now, 1.5, 0.0, True)
    assert len(rows) == 1 and rows[0][2] == 1.0


def test_a_ledger_with_a_broken_price_still_banks_the_time():
    """A missing price costs the row its price, not the clock: the ledger is what the
    window is made of, and dropping the stretch would make the window lie about hours."""
    now = 7_000_000.0
    rows = core.append_stretch([], now, None, 10.0, False)
    assert len(rows) == 1 and rows[0][1] is None
    report = core.rolling_arbitrage(rows, now, hours=24.0)
    assert report["clock_h"] == pytest.approx(0.17)
    assert report["mean_price"] is None

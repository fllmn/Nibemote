# 0022 — The ledger is a file, because a state is 255 characters

Status: accepted (2026-12-15). Amends [0021](0021-the-coast-ends-where-the-price-does.md).

## Context

The rolling 24 h window needs the *stretches* the compressor ran, not a running total:
the day accumulator is one number pair and cannot be re-windowed. So the app kept the
stretches in a persisted entity, `pyscript.nibeopt_arb_rows`, as a JSON list.

It worked for ten minutes. Home Assistant refuses any state longer than 255 characters —
`Invalid state with length 269. State max length is 255 characters` — so the fourth bank
of the day was accepted and the fifth, and every one after it, was not. `state.set` raised,
`_arb_rows_save` logged one warning per tick, and the window froze at the four rows it had
at 11:15 while the app went on publishing a rolling report of those four rows for the rest
of the day. A silent, plausible-looking, permanently wrong number; the card was empty for
the same reason.

The obvious fix — write the JSON to a file — hits the second constraint: pyscript removes
the `open` builtin (`BUILTIN_EXCLUDE` in `eval.py`), so what looks like ordinary Python
raises `NameError` at the one line nobody expects to fail.

## Decision

**The ledger is a JSON file, `/config/pyscript/nibeopt-arb-rows.json`, written through the
`os` module.** One row is `[end_epoch, price, minutes, running]`, the shape
`core.rolling_arbitrage` consumes. `os.open`/`os.read`/`os.write`/`os.replace` are enough
(`with open(...)` is not available inside pyscript), the write is a rename so a tick can
never leave half a ledger, and the file is read once and cached in memory because the tick
touches it every quarter hour.

**The published entity is a count, not the rows.** `pyscript.nibeopt_arb_rows` carries the
number of stretches with `span_h`, `last_end` and `path`: the two numbers that say whether
the ledger behind the window is actually moving, which is exactly the failure that took a
day to notice. Nothing large goes into a state again.

**A stretch keeps its minutes when the price is missing.** `prune_stretches` used to drop a
row whose price would not parse; the window is made of hours, so an unpriced row now keeps
its minutes with `price: null`, the report adds `skipped_h`, and the grid leaves the slot's
price `None` while still counting the runtime in it.

## Evidence

Live, 2026-12-15: 149 backfilled stretches covering 26.0 h of clock and 12.9 h of runtime,
written to the file by `ha_write_file` and read back by the app on the next tick — mean
2.526 SEK/kWh, runtime 2.525, arbitrage **+0.001 SEK/kWh**, headroom 3.77 SEK. Every one of
the 96 quarter-hour slots in the published series carries a price and a run fraction, where
before the fix one did. Backfill is the recovery path after a long outage: the recorder has
the two signals the stretches are made of (compressor running, price), and rebuilding the
window from them is a merge of two change lists, not a replay of the controller.

## What this costs

A file the app owns, outside Home Assistant's own storage, so it is not in a backup unless
`/config` is. If it is lost the window restarts from now — the day accumulator is untouched
and still answers for the day, and the recorder can always be merged back in. `pyscript`
can neither create nor delete files from the MCP server's whitelist, so the file is written
by the app and backfilled by a plain `ha_write_file` on the same path; a `pyscript` script
that is no longer wanted has to be emptied rather than removed.

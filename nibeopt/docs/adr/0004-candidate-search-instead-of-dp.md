# 0004 — Candidate search instead of dynamic programming

Status: accepted (2026-12-01). Supersedes [0002](0002-dp-over-quantised-offsets.md).

## Context

0002 chose dynamic programming over quantised offsets, on the grounds that 18
actions and 144 stages make a shortest path cheap and exact. That reasoning was
about CPython, where the DP measured 0.6 s.

The controller runs in Home Assistant under pyscript, and pyscript does not
import modules the way CPython does: it compiles the source of anything under
`pyscript/` and `pyscript/modules/` through its **own AST evaluator**. So
`nibeopt_core.py` executes under an interpreter, not a compiler. Three
consequences were found by loading it on the machine, not by reading docs:

- The language is a subset. A generator expression in the planner raised
  `NotImplementedError: not implemented ast ast_generatorexp` at load.
- `task.executor` cannot help: it refuses every function pyscript has wrapped,
  which is every function in the app and every function imported from a module.
- Numeric loops cost orders of magnitude more than in CPython. The DP is about
  470k loop iterations; at interpreter speed that is not a hiccup, it is a
  stall every quarter hour, and the container it runs in has been OOM-killed
  before.

## Decision

Plan by enumerating a bounded set of candidate schedules and scoring each with
the same plant, curve, COP and comfort model, then executing the cheapest
feasible one. Twenty-four candidates over 96 intervals is 2,304 sample-steps —
about 46k interpreted operations, measured at 0.069 s in CPython and small
enough to stay plausible under the interpreter.

The candidate set is where the intelligence now lives, so it is explicit:

- constant offsets across a ladder, including the curve itself, which doubles as
  the feasibility reference;
- preheat/coast shapes parameterised by (expensive offset, preheat offset, lead
  time): coast while the price is above the 80th percentile of the horizon,
  preheat for the lead time before such a stretch, sit on the curve otherwise.

Everything that made the output trustworthy survives unchanged: the floor is a
filter on candidates rather than a price, the first step is always inside the
move limit of the current offset, only `first_step` is ever written, and a plan
with no feasible candidate is marked infeasible and refused by the caller.

What is genuinely lost: optimality. The DP could find a trajectory no shape in
this set describes, for example a two-peak day that wants two different coasting
depths. The search cannot, and that is a real limitation to revisit if the
planner ever moves out of the interpreter.

## Alternatives rejected

- **Keep the DP inside pyscript.** Correctness by brute force, at a cost per
  quarter hour that risks the container. Rejected on evidence, not taste.
- **Native `python3` via `shell_command`.** Would keep the DP at full speed, but
  needs the price and outdoor series passed as arguments and the plan handed
  back through a file plus a `command_line` sensor; the machinery and the
  latency outweighed the optimality for a device whose actuator moves once per
  quarter hour anyway.
- **AppDaemon.** Native and clean, but replaces pyscript for the controller and
  adds a second runtime to operate.

## What the first live run actually cost

The 0.069 s above is CPython. On the machine the first complete plan took **34 s**
per tick — long enough that the service call timed out and HA's event loop was
blocked for half a minute every quarter hour. The candidate count was never the
problem; the per-interval calls were. Two of them rebuilt state on every one of
the 2,304 sample-steps:

- `Actuator.clamp()` rebuilt the 21-offset reachable set (twice) for each call,
  from `_schedules`. The distinct offsets are now resolved once per plan.
- `Curve.flow()` copied and sorted its table for each call, from `_simulate`. The
  offset-free flow series is now priced once and passed in.

Same plan, same candidate ranking, **3.3 s** per tick. The lesson is not "the
search is too big" but that anything called inside the interval loop must be
cheap by construction in the interpreter, where a method call costs what a
thousand CPython operations do.

# 0002 — Plan with dynamic programming over quantised offsets

Status: superseded by [0004](0004-candidate-search-instead-of-dp.md) (2026-12-01).

The reasoning below is about CPython, where this measured 0.6 s. pyscript
interprets module code through its own AST evaluator, which makes the loop
count unaffordable in the place it actually has to run.

## Context

The optimiser has to choose, for each 15-minute interval of a 36-hour horizon, one
of 18 reachable integer curve offsets, minimising electricity cost subject to a
room-temperature band and floor. Available approximations of the plant: a 1R1C
model with a radiator law, a curve table, and a COP model — all cheap to
evaluate, none of them accurate enough to pretend the problem is convex.

The conventional answer is a linear program over a continuous offset, then
rounding. Three things make that a poor fit here:

1. The actuator has 18 states. An LP's optimal continuous trajectory rounds to
   something the DP would never choose, precisely where the actuator is coarse.
2. An LP needs a solver. The target runtime is Home Assistant's pyscript, where
   numpy and scipy may not be importable at all, and where a heavy dependency for
   a problem with 18 actions and 144 stages is disproportionate.
3. Comfort is a band with a hard floor on a *predicted* trajectory, and moves
   have a cost. Expressing those as LP constraints is possible but turns a
   transparent search into a modelling exercise.

## Decision

Dynamic programming on a layered graph: state is (interval, room temperature on a
0.1 K grid, current offset), action is the next offset within the per-interval
move limit. Cost per transition is electricity plus a move penalty plus a comfort
penalty. Room-temperature transition is deterministic per (state, action), so the
search is a shortest path in a DAG with roughly 800 states per layer and five
transitions per state: about 0.6 M arithmetic operations for a full 36-hour plan,
which is milliseconds in plain Python and does not depend on any third-party
package.

The details that matter and are easy to get wrong:

- The current offset is part of the state, because the move penalty and the rate
  limit are functions of the transition, not of the target.
- Comfort is priced, not constrained, except for the floor, which is both priced
  steeply and re-checked on the ungridded trajectory afterwards. A priced floor
  keeps the problem always feasible; the re-check is what decides whether the
  plan may be executed.
- The reported trajectory is re-simulated without grid rounding, so the plan that
  is published and the plan that is judged are the same plan.

## Alternatives rejected

- **LP or MILP plus rounding.** Worse solution at the actuator's own resolution,
  and a solver dependency in an environment where I cannot verify one exists.
- **Rule-based peak/off-peak shifting.** Cheaper to write, but it cannot trade a
  degree of preheat against a price ratio, cannot reason about recovery time
  before an expensive block, and cannot be calibrated or audited. It is the
  fallback if the DP proves too hard to fit, not the destination.
- **Reinforcement learning or MPC with a learned model.** The actuator is too
  coarse and the data too thin (10-day recorder retention) to train anything
  that could be trusted with a heating system.

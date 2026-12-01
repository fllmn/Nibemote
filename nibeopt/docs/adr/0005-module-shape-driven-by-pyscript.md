# 0005 — The module's shape follows pyscript's evaluator, not CPython

Status: accepted (2026-12-01).

## Context

`nibeopt_core.py` runs under pyscript's AST evaluator (see 0004). That evaluator
implements a *subset* of Python, and the subset is not documented — it was found
by running the code on the machine. The failure mode that matters here is not the
one that raises: some constructs are accepted and quietly do the wrong thing.

Probes run as a throwaway pyscript app on the HA instance:

| construct | result |
| --- | --- |
| `max`/`min` at module level, in a method, in a nested function | works |
| list comprehension with an `if` inside a method | works |
| nested function, call from a method to a module-level function | works |
| `@staticmethod` | works |
| `@property` on a class | `TypeError: 'EvalFunc' object is not callable` on attribute read |
| `@classmethod` | same `TypeError` when called through the class |
| `super().__init__(...)` | `RuntimeError: super(): __class__ cell not found` |
| `__post_init__` on a dataclass | never runs, no error; fields keep their defaults |

The `@property` row is what broke the first live run: `actuator.min_step` was
compared as if it were an int, and the property getter came back as an object.

## Decision

Shape the module to the subset:

- `Actuator.min_step()` and `max_step()` are **methods**, not properties. Read
  them as calls everywhere, including in tests.
- No inheritance between module classes, so no `super()`.
- No `@classmethod`. `@staticmethod` is fine if it ever helps.
- No `__post_init__`: build derived fields in the dataclass factory functions
  (`Calibration.actuator()`, `Plan` assembly) instead, where a silent no-op is
  impossible because the statement runs.
- Keep the subset guard test (`tests/test_pyscript_subset.py`) as the place that
  records these, one regex per construct, each with the symptom it produced. It
  is cheap and it is the only protection against the silent one.

## Alternatives rejected

- **Convert the controller to native Python (AppDaemon, `shell_command`).**
  Reconsidered and rejected in 0004; the constraint is worked around with a
  contract rather than a rewrite.
- **Only test in HA.** The guard test runs in `make gate` locally and fails at
  the point of the edit, instead of after an upload and a reload.

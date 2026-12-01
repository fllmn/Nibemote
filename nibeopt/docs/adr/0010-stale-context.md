# 0010 — The planner was right; the process running it was old

Status: accepted (2026-12-01).

## Context

The owner reported that the plan had failed again. It had, in the sense that the
dashboard showed a flat offset line at 54.01 SEK, min room 21.11, `notes: chosen from
24 candidates`. The current code generates 30 candidates. The planner was fine; the
process was old.

The chain, each link found by measurement rather than reasoning:

1. `pyscript.reload` re-executes an app but leaves the previous load's time triggers
   registered. Those triggers belong to a context that resolved `import nibeopt_core`
   when it loaded, so they run the old app code against an old module object.
2. A module object is updated *in place* when pyscript reloads it, so a stale app
   context can read the *new* module's defaults. That is why the live plan looked
   current (30 candidates, `-4` at the peak, `equilibrium_room` in play) while the
   publisher had no `core_fingerprint` attribute at all — new module, old app.
3. The instance-stamp guard was supposed to prevent this, and it lost. It compares
   `pyscript.nibeopt_instance` against its own load time, and that read travels through
   pyscript's state cache, which can still return the value from before `state.set`.
   A guard that depends on the same cache as the thing it guards is not a guard.
4. `pyscript.reload` only reloads files whose source or mtime changed. So the "just
   reload it" reflex was a no-op on the occasions nothing had changed.
5. The reload service's wildcard parameter is `global_ctx`, not `global_ctx_only`. The
   wrong key was accepted silently and did a plain reload.
6. Only `homeassistant.reload_config_entry` rebuilt the component from scratch and
   cleared the leftover contexts.

Then, having added a freshness guard, I broke the tick with it: `hass.config.path(...)`
does not survive pyscript's attribute resolution and raises `NameError: name
'hass.config' is not defined`. My `except (OSError, AttributeError, TypeError,
ValueError)` did not include `NameError`, so the guard raised, the tick died before
publishing, and the last good plan sat there getting staler. A guard meant to protect
the pump became the outage.

## Decision

- **The app publishes what it is running**: `core_fingerprint` (built from the module's
  own defaults — capacity, depth, quantile, horizon) and `instance` (load time) on
  `pyscript.nibeopt_plan`. A mismatch between the fingerprint and the code is now
  visible from an entity instead of inferred from a log or a candidate count.
- **A redundant freshness check in front of every tick**: if either source file is
  newer than this context's load time, the tick returns without publishing or writing,
  logs a warning and sets `pyscript.nibeopt_stale`. It does not consult pyscript's
  state, which is the whole point, and it fails *open* on any error — an unreadable
  mtime must not stop a correct instance.
- **Deploy by reloading the config entry**, not the service:

  ```
  homeassistant.reload_config_entry  entry_id: <pyscript's entry id>
  ```

  `ha_get_integration query: "pyscript"` returns the id. `pyscript.reload` is kept for
  the case where a file changed and nothing is lingering, not as the deploy step.
- **Verify with the fingerprint after every deploy.** The plan entity now says which
  planner produced it.

## Consequences

- The failure mode to watch for is no longer "the planner chose badly" but "the
  planner that chose is not the one you edited". Reading `core_fingerprint` next to
  `notes` distinguishes them in one look.
- This matters more than cosmetic: a stale context in `act` mode commands offsets an
  old planner chose. The freshness guard is what stops that, and it is the only
  defence that survives a reload nobody remembered to do properly.
- Two new gauges to keep honest: `pyscript.nibeopt_stale` (should be `off`) and the
  fingerprint (should change when the code does). They belong on the heating
  dashboard, which is where the owner noticed the flat line in the first place.
- pyscript pitfalls are now three, all recorded in the README: no `@property` (ADR-0005),
  stale triggers and module objects after a reload (here), and `hass.config.path`
  raising `NameError` (here). Assume any attribute chain into `hass` is unsupported and
  pass literals instead.
- The honest cost: about forty minutes of a heating system running unknown code before
  the log led to the traceback. The lesson generalises — the app's own error path was
  silent, and only enabling debug logging on `custom_components.pyscript` surfaced it.

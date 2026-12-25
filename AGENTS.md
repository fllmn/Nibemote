# nibemote2 — agent notes

## Commands
- Toolchain is repo-local, uv-managed: pyproject.toml declares esphome, uv.lock pins the resolution, .python-version pins 3.13; `make env` (= `uv sync`) provisions .venv; binary at `.venv/bin/esphome`.
  - `make gate` — the pre-commit verification: validate + compile every config, IRAM-audit the device image, run the plain-C++ decode tests and the ESP Web Tools manifest tests, then the host build against the sim (all checks must pass).
  - `make flash-display` / `make flash-roomunit` — network OTA to the device (`DEVICE=10.42.0.131` by default; `CONFIG=`/`DEVICE=` override).
  - `make logs` — tail the device; `make sim` — the sim gate alone; `make test` — the decode unit tests alone; `make distclean` — drop builds + .venv.
  - Raw esphome works too: `.venv/bin/esphome config|compile|upload configs/nibemote-display.yaml`.
  - CI: `.github/workflows/ci.yml` runs `make gate` on push/PR to main; `release.yml` runs the
    gate, builds dummy-credential binaries via `CI=1 tools/build_release.sh` and publishes a
    GitHub release on tag push (`v*`) or manual dispatch. Dummy credentials come from
    `tools/write_dummy_secrets.sh` (needed before `make gate` — validate reads `!secret`).
    Release notes template: `docs/release-notes.md` ({{VERSION}}/{{COMMIT}} placeholders).
  - Browser install page: `tools/build_release.sh` also emits one ESP Web Tools
    manifest per profile (`<config>.manifest.json` via `tools/write_manifest.py` — both
    profiles are ESP32-S3 and builds are selected by chipFamily, so they cannot share a
    manifest) plus rendered `RELEASE-NOTES.md`. `.github/workflows/publish-pages.yml`
    deploys `static/index.html` + those assets to GitHub Pages (repo Pages source must
    be "GitHub Actions"). Binaries are copied into the Pages artifact at deploy time,
    never committed: release asset URLs cannot be fetched cross-origin from the page
    (esphome/esp-web-tools#521).
- Verify before committing: `make gate`.

## Conventions
- This repo is safety-critical (heating). Never enable TX paths by default; `rs485_bus: active: true` is
  opt-in per config. There is no dedicated sniffer config: passive capture work flips a profile
  config to `role: passive` with `active: false`, and that combination must stay transmit-silent.
- Entity names shared between the two profile configs must stay byte-identical: the HA unique_id is
  `<MAC>/0/<domain>/<name>`, so identical names keep one HA entity across firmware flashes and a
  renamed entity spawns a duplicate. The shared always-on entity set (display rows, F20xx observation,
  counters, symbol strip) is defined ONCE in `configs/packages/nibe-shared-entities.yaml`, included by
  both profile configs via `packages:` — edit shared entities there, never per-config. Only
  profile-specific entities stay in the profile configs (knob range, temp-probe number, TX experiment
  buttons/register address, arm switch). ESPHome merges package lists by concatenation, so an entity
  in the package cannot be removed by a single profile.
- The bus protocol is Nibe legacy framing (NOT Modbus RTU). Docs are split by content, not by evidence
  status: docs/protocol.md = wire behavior, one page, facts only (no capture/provenance citations, no
  negations); docs/commands.md = commands, keys and registers; docs/hypotheses.md = open items with
  their evidence and how to settle them. Keep hypotheses OUT of protocol.md/commands.md; the prior
  ../nibemote repo must be cited as evidence, not trusted as code.
- ISR path rules (rs485_bus): IRAM_ATTR code only, no virtual dispatch, DRAM data only, no logging,
  no allocation. Everything else happens at loop/task level via the wire ring and the task-side units
  (ADR-0001); `make gate` audits that no ISR-reachable symbol leaves IRAM.

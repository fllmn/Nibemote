# nibemote2 — Nibe VVM300/F2025 display replacement (ESPHome firmware)
#
# The esphome toolchain lives in this repo, uv-managed: pyproject.toml declares the
# dependency, uv.lock pins the exact resolution, .python-version pins the
# interpreter. `make env` runs `uv sync` to provision .venv from the lock.

ESPHOME   := .venv/bin/esphome
PY        := .venv/bin/python
CXX       ?= c++
CLANG_TIDY ?= clang-tidy
CLANG_FORMAT ?= clang-format

DEVICE  ?= 10.42.0.131             # the Waveshare ESP32-S3 on the bus (network OTA)
CONFIG  ?= configs/nibemote-display.yaml  # default flash/logs target: the display emulator
VERSION ?= v0.1.0                  # release version for `make release`

DEVICE_CONFIGS := nibemote-display nibemote-roomunit
ALL_CONFIGS    := $(DEVICE_CONFIGS) nibemote-host
STYLE_SOURCES  := $(wildcard components/nibe/*.cpp components/nibe/*.h components/rs485_bus/*.cpp components/rs485_bus/*.h tests/*.cpp tests/stubs/esphome/core/*.h)

.DEFAULT_GOAL := help
.PHONY: help env validate compile sim gate test test-observer test-profile test-display test-queries test-txqueue test-publish test-emulator test-txpolicy test-tracker test-config test-manifest tidy format format-check iram-audit flash flash-display flash-roomunit logs clean distclean release

help: ## list targets
	@grep -hE '^[a-z-]+:.*?##' $(MAKEFILE_LIST) | awk 'BEGIN{FS=":.*?## "}{printf "  %-16s %s\n",$$1,$$2}'

env: ## provision .venv from pyproject/uv.lock (uv sync)
	uv sync

validate: env ## validate every config yaml
	@for c in $(ALL_CONFIGS); do echo "== validate $$c"; \
	  $(ESPHOME) config configs/$$c.yaml >/dev/null || exit 1; done
	@echo "all configs valid"

compile: env ## compile both device builds + the host build
	@for c in $(ALL_CONFIGS); do echo "== compile $$c"; \
	  $(ESPHOME) compile configs/$$c.yaml >/dev/null || exit 1; done
	@echo "all configs compiled"

test: ## plain-C++ tests for the pure codec helpers
	@$(CXX) -std=c++20 -Wall -Wextra -Werror -O1 -Icomponents/nibe tests/test_codec.cpp components/nibe/nibe_codec.cpp -o /tmp/nibemote-codec-test
	@/tmp/nibemote-codec-test; rc=$$?; rm -f /tmp/nibemote-codec-test; exit $$rc

test-observer: ## plain-C++ tests for foreign-node observation snapshots and pairing
	@$(CXX) -std=c++20 -Wall -Wextra -Werror -O1 -Icomponents/nibe tests/test_observer.cpp components/nibe/nibe_observer.cpp components/nibe/nibe_codec.cpp -o /tmp/nibemote-observer-test
	@/tmp/nibemote-observer-test; rc=$$?; rm -f /tmp/nibemote-observer-test; exit $$rc

test-profile: ## plain-C++ tests for profile capability/config policy resolution
	@$(CXX) -std=c++20 -Wall -Wextra -Werror -O1 -Icomponents/nibe tests/test_profile.cpp -o /tmp/nibemote-profile-test
	@/tmp/nibemote-profile-test; rc=$$?; rm -f /tmp/nibemote-profile-test; exit $$rc

test-display: ## plain-C++ tests for snapshot-based JSON and HTML rendering
	@$(CXX) -std=c++20 -Wall -Wextra -Werror -O1 -Icomponents/nibe tests/test_display.cpp components/nibe/nibe_display.cpp components/nibe/nibe_codec.cpp -o /tmp/nibemote-display-test
	@/tmp/nibemote-display-test; rc=$$?; rm -f /tmp/nibemote-display-test; exit $$rc

test-queries: ## plain-C++ tests for task-side query payloads and repeat policy
	@$(CXX) -std=c++20 -Wall -Wextra -Werror -Wno-unused-parameter -O1 -Itests/stubs -Icomponents/nibe tests/test_queries.cpp components/nibe/nibe_queries.cpp components/nibe/nibe_codec.cpp -o /tmp/nibemote-query-test
	@/tmp/nibemote-query-test; rc=$$?; rm -f /tmp/nibemote-query-test; exit $$rc

test-txqueue: ## plain-C++ tests for the outbound queue module (occupancy, expiry, fenceposts)
	@$(CXX) -std=c++20 -Wall -Wextra -Werror -O1 -Itests/stubs -Icomponents/nibe tests/test_txqueue.cpp -o /tmp/nibemote-txqueue-test
	@/tmp/nibemote-txqueue-test; rc=$$?; rm -f /tmp/nibemote-txqueue-test; exit $$rc

test-publish: ## plain-C++ tests for the entity-sink adapter (routing and publish ordering, fake sinks)
	@$(CXX) -std=c++20 -Wall -Wextra -Werror -O1 -DUSE_TEXT_SENSOR -DUSE_SENSOR -DUSE_BINARY_SENSOR -Itests/stubs -Icomponents/nibe tests/test_publish.cpp components/nibe/nibe_publish.cpp components/nibe/nibe_observer.cpp components/nibe/nibe_codec.cpp components/nibe/nibe_screen.cpp -o /tmp/nibemote-publish-test
	@/tmp/nibemote-publish-test; rc=$$?; rm -f /tmp/nibemote-publish-test; exit $$rc

test-emulator: ## plain-C++ tests for the own-slot emulator policy (answer matrix, data[1] source, push receipts)
	@$(CXX) -std=c++20 -Wall -Wextra -Werror -Wno-unused-parameter -O1 -Itests/stubs -Icomponents/nibe tests/test_emulator.cpp components/nibe/nibe_emulator.cpp components/nibe/nibe_codec.cpp -o /tmp/nibemote-emulator-test
	@/tmp/nibemote-emulator-test; rc=$$?; rm -f /tmp/nibemote-emulator-test; exit $$rc

test-txpolicy: ## plain-C++ tests for the TX safety policy matrix (profiles x opt-ins x request kinds x arm gate)
	@$(CXX) -std=c++20 -Wall -Wextra -Werror -O1 -Icomponents/nibe tests/test_tx_policy.cpp -o /tmp/nibemote-txpolicy-test
	@/tmp/nibemote-txpolicy-test; rc=$$?; rm -f /tmp/nibemote-txpolicy-test; exit $$rc

test-tracker: ## dual-FSM agreement tests: ISR slot tracker vs task parser on identical byte streams
	@$(CXX) -std=c++20 -Wall -Wextra -Werror -Wno-unused-parameter -O1 -Itests/stubs -Icomponents/nibe tests/test_tracker.cpp components/nibe/nibe_tracker.cpp components/nibe/nibe_wire.cpp -o /tmp/nibemote-tracker-test
	@/tmp/nibemote-tracker-test; rc=$$?; rm -f /tmp/nibemote-tracker-test; exit $$rc

test-config: env ## public ESPHome schema tests for the room-unit report path
	@$(PY) tests/test_nibe_config.py

test-manifest: env ## ESP Web Tools manifest generation tests (structure, offsets, hashes)
	@$(PY) tests/test_manifest.py

# Optional style checks: deliberately not prerequisites of compile, gate, or flash.
tidy: env ## report clang-tidy findings on pure protocol modules (not in gate)
	@CLANG_TIDY="$(CLANG_TIDY)" $(PY) tools/run_clang_tidy.py

format: ## apply the repo .clang-format to repo-owned C++ (optional)
	@$(CLANG_FORMAT) -i $(STYLE_SOURCES)

format-check: ## check repo-owned C++ formatting without modifying files (optional)
	@$(CLANG_FORMAT) --dry-run --Werror $(STYLE_SOURCES)

iram-audit: ## fail if an ISR-path symbol sits in flash (after device builds)
	@for c in $(DEVICE_CONFIGS); do echo "== IRAM audit $$c"; \
	  $(PY) tools/iram_audit.py configs/.esphome/build/$$c/build/firmware.elf || exit 1; \
	done

sim: env ## run the host build against sim/vvm300_sim.py (all checks must pass)
	@pat='[c]onfigs/.esphome/build/nibemote-host/.pioenvs/nibemote-host/program'; \
	  pkill -f "$$pat" 2>/dev/null || true; \
	  $(ESPHOME) run configs/nibemote-host.yaml > /tmp/nibemote-host-run.log 2>&1 & \
	  host=$$!; trap 'kill $$host 2>/dev/null; pkill -f "$$pat" 2>/dev/null' EXIT; \
	  ok=0; for i in $$(seq 1 60); do \
	    $(PY) -c "import socket; socket.create_connection(('127.0.0.1', 6638), 0.25).close()" \
	      2>/dev/null && { ok=1; break; }; sleep 1; \
	  done; \
	  if [ $$ok -ne 1 ]; then echo "host firmware never opened tcp_uart 6638 (see /tmp/nibemote-host-run.log)" >&2; exit 1; fi; \
	  $(PY) sim/vvm300_sim.py; rc=$$?; kill $$host 2>/dev/null; pkill -f "$$pat" 2>/dev/null; exit $$rc

gate: validate compile iram-audit test test-observer test-profile test-display test-queries test-txqueue test-publish test-emulator test-txpolicy test-tracker test-config test-manifest sim ## pre-commit gate: all configs, IRAM, codec/observer/profile/display/query/txqueue/publish/emulator/txpolicy/tracker/config/manifest tests, host sim

flash: env ## OTA-flash CONFIG to DEVICE (default: display emulator)
	$(ESPHOME) upload --device $(DEVICE) $(CONFIG)

flash-display: CONFIG = configs/nibemote-display.yaml
flash-roomunit: CONFIG = configs/nibemote-roomunit.yaml
flash-display: flash ## flash the display emulator (nibemote-display.yaml)
flash-roomunit: flash ## flash the room unit emulator (nibemote-roomunit.yaml)

release: env ## build distributable binaries (dummy wifi) into dist/$(VERSION) — run make gate first; tag/push/gh release are left to the operator
	@tools/build_release.sh $(VERSION)

logs: env ## tail live logs of DEVICE (Ctrl-C to stop)
	$(ESPHOME) logs --device $(DEVICE) $(CONFIG)

clean: env ## remove esphome build directories
	@for c in $(ALL_CONFIGS); do $(ESPHOME) clean configs/$$c.yaml; done

distclean: clean ## clean + drop .venv
	rm -rf .venv

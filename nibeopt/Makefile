# nibeopt — independent of the nibemote2 firmware toolchain.
# `make check` is the gate: the core has no Home Assistant in it, so the whole
# decision path is tested in a plain interpreter.

PYTHON ?= uv run --project . python

.PHONY: check test lint deploy-notes

check: test

test:
	$(PYTHON) -m pytest

deploy-notes:
	@echo "Copy, by hand, into the Home Assistant config directory:"
	@echo "  nibeopt_core.py            -> config/pyscript/modules/nibeopt_core.py"
	@echo "  pyscript/nibeopt.py        -> config/pyscript/nibeopt.py"
	@echo "  pyscript/vvm300-calibrate.py -> config/pyscript/vvm300-calibrate.py"
	@echo "Requires pyscript: allow_all_imports: true in configuration.yaml."
	@echo "HA side: ha/vvm300_set_heat_curve_displace.yaml and ha/input_select.nibeopt_mode.yaml"

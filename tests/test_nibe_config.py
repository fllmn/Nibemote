#!/usr/bin/env python3
"""Public ESPHome schema checks for compile-time node profiles."""

import importlib
import importlib.util
import itertools
import sys
import unittest
from pathlib import Path

import esphome.config_validation as cv

ROOT = Path(__file__).resolve().parents[1]


def _load_module(name, path, package=False):
    kwargs = {"submodule_search_locations": [str(path.parent)]} if package else {}
    spec = importlib.util.spec_from_file_location(name, path, **kwargs)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


# Load the repo-local external components, not an installed copy of nibe.
_load_module("esphome.components.rs485_bus", ROOT / "components/rs485_bus/__init__.py")
nibe = _load_module("nibe_under_test", ROOT / "components/nibe/__init__.py", package=True)
number = importlib.import_module("nibe_under_test.number")


def nibe_config(**overrides):
    config = {
        "rs485_bus_id": "nibe_rs485",
        "role": "emulator",
        "profile": "room_unit",
        "address": 0x00FA,
    }
    config.update(overrides)
    return config


_number_ids = itertools.count()


def number_config(**overrides):
    suffix = next(_number_ids)
    config = {
        "id": f"probe_temp_number_{suffix}",
        "name": f"Temp probe temperature {suffix}",
        "nibe_id": "nibe_bus",
        "probe_temp": True,
        "min_value": -79.0,
        "max_value": 88.7,
        "step": 0.1,
    }
    config.update(overrides)
    return config


class NodeProfileConfigTest(unittest.TestCase):
    def test_profile_selects_cpp_type_and_defaults(self):
        panel = nibe_config(profile="panel")
        del panel["address"]
        panel = nibe.CONFIG_SCHEMA(panel)
        self.assertIs(panel["id"].type, nibe.PanelNibeBus)
        self.assertEqual(panel["address"], 0x00F9)
        self.assertTrue(panel["key_controls"])
        self.assertTrue(panel["menu_reply"])

        room = nibe_config()
        del room["address"]
        room = nibe.CONFIG_SCHEMA(room)
        self.assertIs(room["id"].type, nibe.RoomUnitNibeBus)
        self.assertEqual(room["address"], 0x00FA)
        self.assertFalse(room["key_controls"])
        self.assertFalse(room["menu_reply"])
        self.assertEqual(room["report_setpoint_byte"], 0x67)

    def test_default_profile_is_panel_for_backward_compatibility(self):
        raw = nibe_config()
        del raw["profile"]
        del raw["address"]
        config = nibe.CONFIG_SCHEMA(raw)
        self.assertEqual(config["profile"], "panel")
        self.assertIs(config["id"].type, nibe.PanelNibeBus)
        self.assertEqual(config["address"], 0x00F9)
        self.assertTrue(config["key_controls"])

    def test_profile_address_mismatch_is_rejected(self):
        for profile, address in (("panel", 0x00FA), ("room_unit", 0x00F9)):
            with self.subTest(profile=profile, address=address):
                with self.assertRaises(cv.Invalid):
                    nibe.CONFIG_SCHEMA(nibe_config(profile=profile, address=address))

    def test_key_controls_are_an_explicit_room_unit_opt_in(self):
        room = nibe.CONFIG_SCHEMA(nibe_config(key_controls=True))
        self.assertTrue(room["key_controls"])

        panel = nibe.CONFIG_SCHEMA(
            nibe_config(profile="panel", address=0x00F9, key_controls=False)
        )
        self.assertFalse(panel["key_controls"])

    def test_key_controls_require_the_emulator_role(self):
        for profile, address in (("panel", 0x00F9), ("room_unit", 0x00FA)):
            with self.subTest(profile=profile):
                passive = nibe.CONFIG_SCHEMA(
                    nibe_config(role="passive", profile=profile, address=address)
                )
                self.assertFalse(passive["key_controls"])
                with self.assertRaises(cv.Invalid):
                    nibe.CONFIG_SCHEMA(
                        nibe_config(
                            role="passive",
                            profile=profile,
                            address=address,
                            key_controls=True,
                        )
                    )

    def test_panel_only_behaviors_are_rejected_for_room_unit(self):
        for key in ("menu_reply", "d4_reply"):
            with self.subTest(key=key):
                with self.assertRaises(cv.Invalid):
                    nibe.CONFIG_SCHEMA(nibe_config(**{key: True}))

    def test_report_setpoint_byte_is_room_unit_only(self):
        with self.assertRaises(cv.Invalid):
            nibe.CONFIG_SCHEMA(
                nibe_config(profile="panel", address=0x00F9, report_setpoint_byte=0x67)
            )


class RoomUnitReportConfigTest(unittest.TestCase):
    def test_report_paths_require_the_room_unit_emulator(self):
        for enable_key in ("temp_probe", "temp_probe_volunteer"):
            for overrides in (
                {"role": "passive"},
                {"profile": "panel", "address": 0x00F9},
            ):
                with self.subTest(enable_key=enable_key, overrides=overrides):
                    with self.assertRaises(cv.Invalid):
                        nibe.CONFIG_SCHEMA(nibe_config(**{enable_key: True}, **overrides))

    def test_report_paths_reject_their_combination(self):
        with self.assertRaises(cv.Invalid):
            nibe.CONFIG_SCHEMA(nibe_config(temp_probe=True, temp_probe_volunteer=True))

    def test_existing_panel_and_sniffer_configs_remain_valid(self):
        for role in ("passive", "emulator"):
            with self.subTest(role=role):
                config = nibe.CONFIG_SCHEMA(
                    nibe_config(role=role, profile="panel", address=0x00F9)
                )
                self.assertIs(config["id"].type, nibe.PanelNibeBus)
                self.assertEqual(config["key_controls"], role == "emulator")
                self.assertFalse(config["temp_probe"])
                self.assertFalse(config["temp_probe_volunteer"])


class RoomUnitTemperatureNumberTest(unittest.TestCase):
    def test_initial_temperature_defaults_to_the_neutral_18_c(self):
        config = number.CONFIG_SCHEMA(number_config())
        self.assertEqual(config["initial_value"], 18.0)

    def test_explicit_initial_temperature_is_accepted(self):
        config = number.CONFIG_SCHEMA(number_config(initial_value=21.5))
        self.assertEqual(config["initial_value"], 21.5)

    def test_initial_temperature_must_fit_the_lookup_and_number_ranges(self):
        for value in (-79.1, 88.8):
            with self.subTest(value=value):
                with self.assertRaises(cv.Invalid):
                    number.CONFIG_SCHEMA(number_config(initial_value=value))
        with self.assertRaises(cv.Invalid):
            number.CONFIG_SCHEMA(number_config(min_value=10.0, max_value=30.0, initial_value=9.9))

    def test_raw_report_id_and_command_modes_are_not_public(self):
        for mode in ("probe_id", "probe_cmd"):
            with self.subTest(mode=mode):
                with self.assertRaises(cv.Invalid):
                    number.CONFIG_SCHEMA(number_config(**{mode: True}, probe_temp=False))


if __name__ == "__main__":
    unittest.main()

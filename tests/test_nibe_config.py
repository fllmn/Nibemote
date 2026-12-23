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
        panel = nibe.CONFIG_SCHEMA(nibe_config(profile="panel"))
        self.assertIs(panel["id"].type, nibe.PanelNibeBus)
        self.assertNotIn("address", panel)  # fixed by the C++ profile
        self.assertTrue(panel["key_controls"])
        self.assertTrue(panel["menu_reply"])
        self.assertEqual(panel["request_byte"], 0x88)  # derived panel default

        room = nibe.CONFIG_SCHEMA(nibe_config())
        self.assertIs(room["id"].type, nibe.RoomUnitNibeBus)
        self.assertNotIn("address", room)
        self.assertFalse(room["key_controls"])
        self.assertFalse(room["menu_reply"])
        self.assertEqual(room["report_setpoint_byte"], 0x67)
        self.assertNotIn("request_byte", room)  # panel-only key

    def test_default_profile_is_panel_for_backward_compatibility(self):
        raw = nibe_config()
        del raw["profile"]
        config = nibe.CONFIG_SCHEMA(raw)
        self.assertEqual(config["profile"], "panel")
        self.assertIs(config["id"].type, nibe.PanelNibeBus)
        self.assertNotIn("address", config)
        self.assertTrue(config["key_controls"])

    def test_address_is_not_a_config_item(self):
        # The bus address is fixed by the compile-time profile; the schema
        # rejects an `address` key outright instead of validating it.
        with self.assertRaises(cv.Invalid):
            nibe.CONFIG_SCHEMA(nibe_config(address=0x00FA))
        with self.assertRaises(cv.Invalid):
            nibe.CONFIG_SCHEMA(nibe_config(profile="panel", address=0x00F9))

    def test_key_controls_are_an_explicit_room_unit_opt_in(self):
        room = nibe.CONFIG_SCHEMA(nibe_config(key_controls=True))
        self.assertTrue(room["key_controls"])

        panel = nibe.CONFIG_SCHEMA(
            nibe_config(profile="panel", key_controls=False)
        )
        self.assertFalse(panel["key_controls"])

    def test_key_controls_require_the_emulator_role(self):
        for profile in ("panel", "room_unit"):
            with self.subTest(profile=profile):
                passive = nibe.CONFIG_SCHEMA(
                    nibe_config(role="passive", profile=profile)
                )
                self.assertFalse(passive["key_controls"])
                with self.assertRaises(cv.Invalid):
                    nibe.CONFIG_SCHEMA(
                        nibe_config(
                            role="passive",
                            profile=profile,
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
                nibe_config(profile="panel", report_setpoint_byte=0x67)
            )

    def test_request_byte_is_panel_only(self):
        panel = nibe.CONFIG_SCHEMA(nibe_config(profile="panel"))
        self.assertEqual(panel["request_byte"], 0x88)  # derived default
        explicit = nibe.CONFIG_SCHEMA(nibe_config(profile="panel", request_byte=0x67))
        self.assertEqual(explicit["request_byte"], 0x67)
        # room_unit: the data[1] setpoint comes solely from report_setpoint_byte
        with self.assertRaises(cv.Invalid):
            nibe.CONFIG_SCHEMA(nibe_config(request_byte=0x67))

class RoomUnitReportConfigTest(unittest.TestCase):
    def test_report_paths_require_the_room_unit_emulator(self):
        for enable_key in ("temp_probe", "temp_probe_volunteer"):
            for overrides in (
                {"role": "passive"},
                {"profile": "panel"},
            ):
                with self.subTest(enable_key=enable_key, overrides=overrides):
                    with self.assertRaises(cv.Invalid):
                        nibe.CONFIG_SCHEMA(nibe_config(**{enable_key: True}, **overrides))

    def test_report_paths_reject_their_combination(self):
        with self.assertRaises(cv.Invalid):
            nibe.CONFIG_SCHEMA(nibe_config(temp_probe=True, temp_probe_volunteer=True))

    def test_panel_profile_passive_and_emulator_roles_remain_valid(self):
        for role in ("passive", "emulator"):
            with self.subTest(role=role):
                config = nibe.CONFIG_SCHEMA(
                    nibe_config(role=role, profile="panel")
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


class TxPolicyAgreementTest(unittest.TestCase):
    """The C++ profile capabilities (nibe_profile.h, consumed by TxPolicy) and
    the Python schema validation must agree — one matrix, two layers, checked."""

    @staticmethod
    def _cpp_capabilities():
        """Parse the two NodeProfile initializers in nibe_profile.h: each
        capability boolean carries a labeling comment."""
        import re

        text = (ROOT / "components/nibe/nibe_profile.h").read_text()
        labels = {
            "content request": "allow_content_request",
            "key/knob": "allow_key_controls",
            "panel register/menu-state": "allow_panel_experiments",
            "raw web experiments": "allow_raw_experiments",
            "menu reply": "allow_menu_reply",
            "panel register-block": "allow_register_answers",
            "clock reply": "allow_clock_reply",
            "RE 10 temperature report": "allow_temperature_report",
        }
        caps = {}
        for profile in ("PANEL_PROFILE", "ROOM_UNIT_PROFILE"):
            block = re.search(profile + r"\{(.*?)\};", text, re.S).group(1)
            mapping = {}
            for value, comment in re.findall(r"(true|false),\s*// ([^\n]+)", block):
                for prefix, name in labels.items():
                    if comment.startswith(prefix):
                        mapping[name] = value == "true"
            missing = set(labels.values()) - set(mapping)
            assert not missing, f"{profile}: unparsed capabilities {missing}"
            caps[profile] = mapping
        return caps

    @staticmethod
    def _profiles():
        return (("PANEL_PROFILE", "panel"),
                ("ROOM_UNIT_PROFILE", "room_unit"))

    def test_menu_reply_and_clock_reply_agree_with_the_schema(self):
        caps = self._cpp_capabilities()
        for cpp_profile, profile in self._profiles():
            for key, cap in (("menu_reply", "allow_menu_reply"),
                             ("d4_reply", "allow_clock_reply")):
                with self.subTest(profile=profile, key=key):
                    if caps[cpp_profile][cap]:
                        config = nibe.CONFIG_SCHEMA(
                            nibe_config(profile=profile, **{key: True}))
                        self.assertTrue(config[key])
                    else:
                        with self.assertRaises(cv.Invalid):
                            nibe.CONFIG_SCHEMA(
                                nibe_config(profile=profile, **{key: True}))

    def test_report_paths_agree_with_the_schema(self):
        caps = self._cpp_capabilities()
        for cpp_profile, profile in self._profiles():
            for key in ("temp_probe", "temp_probe_volunteer"):
                with self.subTest(profile=profile, key=key):
                    if caps[cpp_profile]["allow_temperature_report"]:
                        config = nibe.CONFIG_SCHEMA(
                            nibe_config(profile=profile, **{key: True}))
                        self.assertTrue(config[key])
                    else:
                        with self.assertRaises(cv.Invalid):
                            nibe.CONFIG_SCHEMA(
                                nibe_config(profile=profile, **{key: True}))

    def test_key_controls_capability_agrees_with_the_schema(self):
        caps = self._cpp_capabilities()
        for cpp_profile, profile in self._profiles():
            with self.subTest(profile=profile):
                # both profiles carry the captured key grammar; the schema
                # allows the opt-in for both (emulator role required)
                self.assertTrue(caps[cpp_profile]["allow_key_controls"])
                config = nibe.CONFIG_SCHEMA(
                    nibe_config(profile=profile, key_controls=True))
                self.assertTrue(config["key_controls"])

    def test_report_setpoint_byte_agrees_with_the_schema(self):
        caps = self._cpp_capabilities()
        for cpp_profile, profile in self._profiles():
            with self.subTest(profile=profile):
                if caps[cpp_profile]["allow_temperature_report"]:
                    config = nibe.CONFIG_SCHEMA(
                        nibe_config(profile=profile,
                                    report_setpoint_byte=0x67))
                    self.assertEqual(config["report_setpoint_byte"], 0x67)
                else:
                    with self.assertRaises(cv.Invalid):
                        nibe.CONFIG_SCHEMA(
                            nibe_config(profile=profile,
                                        report_setpoint_byte=0x67))


class KnobEnvelopeAgreementTest(unittest.TestCase):
    """The knob envelope has one source of truth: the C++ node profile
    (nibe_profile.h). The YAML number traits must agree with it — NibeKnobNumber
    ::setup() re-asserts the traits from the profile at runtime, and this test
    fails the build if a config's range drifts from the profile it selects."""

    @staticmethod
    def _cpp_knob_envelope():
        import re

        text = (ROOT / "components/nibe/nibe_profile.h").read_text()
        envelope = {}
        for profile in ("PANEL_PROFILE", "ROOM_UNIT_PROFILE"):
            block = re.search(profile + r"\{(.*?)\};", text, re.S).group(1)
            knob_min = int(re.search(r"(\d+),\s*// knob minimum", block).group(1))
            knob_max = int(re.search(r"(\d+),\s*// knob maximum", block).group(1))
            envelope[profile] = (knob_min, knob_max)
        return envelope

    @staticmethod
    def _config_knob_envelopes():
        """(config file, profile, min, max) for every config with a knob number."""
        import re

        profiles = {"panel": "PANEL_PROFILE", "room_unit": "ROOM_UNIT_PROFILE"}
        found = []
        for path in sorted((ROOT / "configs").glob("*.yaml")):
            text = path.read_text()
            lines = text.splitlines()
            for index, line in enumerate(lines):
                if re.match(r"\s*knob:\s*true", line):
                    window = "\n".join(lines[index : index + 15])
                    min_value = float(re.search(r"min_value:\s*([\d.]+)", window).group(1))
                    max_value = float(re.search(r"max_value:\s*([\d.]+)", window).group(1))
                    profile_match = re.search(r"^\s*profile:\s*(\w+)", text, re.M)
                    profile = profile_match.group(1) if profile_match else "panel"
                    found.append((path.name, profiles[profile], min_value, max_value))
        return found

    def test_every_config_knob_range_matches_its_profile(self):
        envelope = self._cpp_knob_envelope()
        configs = self._config_knob_envelopes()
        self.assertTrue(configs, "no knob numbers found in configs — test is vacuous")
        for name, cpp_profile, min_value, max_value in configs:
            with self.subTest(config=name):
                knob_min, knob_max = envelope[cpp_profile]
                self.assertEqual(min_value, float(knob_min),
                                 f"{name} min_value drifts from {cpp_profile}")
                self.assertEqual(max_value, float(knob_max),
                                 f"{name} max_value drifts from {cpp_profile}")

    def test_profile_envelopes_are_sane(self):
        envelope = self._cpp_knob_envelope()
        for profile, (knob_min, knob_max) in envelope.items():
            with self.subTest(profile=profile):
                self.assertLessEqual(knob_min, knob_max)
                self.assertGreaterEqual(knob_min, 0)
                self.assertLessEqual(knob_max, 255)


if __name__ == "__main__":
    unittest.main()

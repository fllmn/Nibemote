import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components.rs485_bus import RS485Bus
from esphome.const import CONF_ID

CODEOWNERS = ["@mans"]
DEPENDENCIES = ["rs485_bus"]
MULTI_CONF = True

nibe_ns = cg.esphome_ns.namespace("nibe")
NibeBus = nibe_ns.class_("NibeBus", cg.Component)
PanelNibeBus = nibe_ns.class_("PanelNibeBus", NibeBus)
RoomUnitNibeBus = nibe_ns.class_("RoomUnitNibeBus", NibeBus)

CONF_ROLE = "role"
CONF_PROFILE = "profile"
CONF_RS485_BUS_ID = "rs485_bus_id"
CONF_NIBE_ID = "nibe_id"
CONF_KEY_CONTROLS = "key_controls"
CONF_MENU_REPLY = "menu_reply"
CONF_NIBE_LOG_LEVEL = "log_level"
CONF_DISPLAY_WEB_PORT = "display_web_port"
CONF_D4_REPLY = "d4_reply"
CONF_D4_TAIL = "d4_tail"
CONF_D4_TIME_ID = "d4_time_id"
CONF_REQUEST_BYTE = "request_byte"
CONF_REPORT_SETPOINT_BYTE = "report_setpoint_byte"
CONF_TEMP_PROBE = "temp_probe"  # RE 10 probe: answer master 0x33 pushes in-window (hypotheses.md 7)
CONF_TEMP_PROBE_VOLUNTEER = "temp_probe_volunteer"  # ...or volunteer the report on granted polls (no key)
CONF_TEMP_PROBE_VOLUNTEER_PERIOD_MS = "temp_probe_volunteer_period_ms"

ROLE_PASSIVE = "passive"
ROLE_EMULATOR = "emulator"
PROFILE_PANEL = "panel"
PROFILE_ROOM_UNIT = "room_unit"


def _role(value):
    cv.check_not_templatable(value)
    value = cv.string(value)
    if value not in (ROLE_PASSIVE, ROLE_EMULATOR):
        raise cv.Invalid(f"role must be '{ROLE_PASSIVE}' or '{ROLE_EMULATOR}'")
    return value


def _profile(value):
    cv.check_not_templatable(value)
    value = cv.string(value)
    if value not in (PROFILE_PANEL, PROFILE_ROOM_UNIT):
        raise cv.Invalid(f"profile must be '{PROFILE_PANEL}' or '{PROFILE_ROOM_UNIT}'")
    return value


def _validate_node_profile(config):
    """Select the C++ type and enforce the immutable profile's behavior contract."""
    profile = config[CONF_PROFILE]
    if profile == PROFILE_PANEL:
        config[CONF_ID].type = PanelNibeBus
    else:
        config[CONF_ID].type = RoomUnitNibeBus
    # The bus address is fixed by the compile-time profile (nibe_profile.h:
    # PANEL_PROFILE.address / ROOM_UNIT_PROFILE.address) — it is not a config
    # item, so the schema accepts no `address` key at all.

    if CONF_KEY_CONTROLS not in config:
        config[CONF_KEY_CONTROLS] = (
            profile == PROFILE_PANEL and config[CONF_ROLE] == ROLE_EMULATOR
        )
    if config[CONF_KEY_CONTROLS] and config[CONF_ROLE] != ROLE_EMULATOR:
        raise cv.Invalid("key_controls requires role: emulator")

    if CONF_MENU_REPLY not in config:
        config[CONF_MENU_REPLY] = profile == PROFILE_PANEL
    if config[CONF_MENU_REPLY] and profile != PROFILE_PANEL:
        raise cv.Invalid("menu_reply is a panel-only behavior")
    if config[CONF_D4_REPLY] and profile != PROFILE_PANEL:
        raise cv.Invalid("d4_reply is a panel-only behavior")

    answer_path = config[CONF_TEMP_PROBE]
    volunteer_path = config[CONF_TEMP_PROBE_VOLUNTEER]
    if answer_path and volunteer_path:
        raise cv.Invalid("enable at most one RE 10 report path")
    if answer_path or volunteer_path:
        if config[CONF_ROLE] != ROLE_EMULATOR:
            raise cv.Invalid("RE 10 report paths require role: emulator")
        if profile != PROFILE_ROOM_UNIT:
            raise cv.Invalid("RE 10 report paths require profile: room_unit")

    if CONF_REPORT_SETPOINT_BYTE in config:
        if profile != PROFILE_ROOM_UNIT:
            raise cv.Invalid("report_setpoint_byte requires profile: room_unit")
    elif profile == PROFILE_ROOM_UNIT:
        config[CONF_REPORT_SETPOINT_BYTE] = 0x67

    if profile == PROFILE_PANEL:
        config.setdefault(CONF_REQUEST_BYTE, 0x88)
    elif CONF_REQUEST_BYTE in config:
        raise cv.Invalid(
            "request_byte is panel-only; the room_unit data[1] setpoint "
            "comes from report_setpoint_byte"
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(NibeBus),
            cv.Required(CONF_RS485_BUS_ID): cv.use_id(RS485Bus),
            # sniffer: captures only; emulator: answers polls, requests rows, replies
            # 0x62, delivers queued keys (protocol.md) — requires active: true, and a
            # passive transport is refused loudly at setup
            cv.Optional(CONF_ROLE, default=ROLE_PASSIVE): _role,
            # Compile-time profile selection; panel remains the backward-compatible default.
            cv.Optional(CONF_PROFILE, default=PROFILE_PANEL): _profile,
            # Captured key/knob grammar only; register/menu-state/raw paths stay separate.
            cv.Optional(CONF_KEY_CONTROLS): cv.boolean,
            cv.Optional(CONF_MENU_REPLY): cv.boolean,
            # NOTE: all emulator timings are FIXED wire-measured C++ constants (nibe_bus.h):
            # poll 2400us, grant 160us, gap 180us, close 670us, push_ack 15.4ms, burst/breath 2/2, no-poll 30s
            cv.Optional(CONF_DISPLAY_WEB_PORT, default=0): cv.int_range(min=0, max=65535),
            cv.Optional(CONF_D4_REPLY, default=False): cv.boolean,
            cv.Optional(CONF_D4_TAIL, default=0): cv.int_range(min=0, max=0xFF),  # 0 = auto: day-of-week
            cv.Optional(CONF_D4_TIME_ID): cv.use_id("time.RealTimeClock"),
            # Panel-only request/key data[1] (default 0x88, derived in
            # _validate_node_profile). Rejected for room_unit: there the
            # data[1] setpoint comes solely from report_setpoint_byte.
            cv.Optional(CONF_REQUEST_BYTE): cv.int_range(min=0, max=0xFF),
            # RE 10 shared report/content/key setpoint byte; independent on the panel.
            cv.Optional(CONF_REPORT_SETPOINT_BYTE): cv.int_range(min=0, max=0xFF),
            # RE 10 temperature probe: answer master 0x33 pushes in-window with a candidate
            # report frame (cmd/id/temp from the probe numbers) — hypotheses.md 7
            cv.Optional(CONF_TEMP_PROBE, default=False): cv.boolean,
            # ...or volunteer the same report frame on granted polls, period-gated — the
            # no-key delivery path (keys navigate the master's menu; hypotheses.md 7)
            cv.Optional(CONF_TEMP_PROBE_VOLUNTEER, default=False): cv.boolean,
            cv.Optional(CONF_TEMP_PROBE_VOLUNTEER_PERIOD_MS, default=5000): cv.int_range(min=1000, max=60000),
            # 0 = 10s summary, 1 = + one line per exchange, 2 = + per-event wire detail
            cv.Optional(CONF_NIBE_LOG_LEVEL, default=1): cv.int_range(min=0, max=2),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _validate_node_profile,
)


async def to_code(config):
    # d4_reply without d4_time_id: host epoch = real time; bare ESP32 = 1970 (refused by the validity gate)
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    bus = await cg.get_variable(config[CONF_RS485_BUS_ID])
    cg.add(var.attach_to(bus))
    cg.add(var.set_emulator_role(config[CONF_ROLE] == ROLE_EMULATOR))
    cg.add(var.set_key_controls(config[CONF_KEY_CONTROLS]))
    cg.add(var.set_menu_reply(config[CONF_MENU_REPLY]))
    if config[CONF_DISPLAY_WEB_PORT]:
        cg.add(var.set_display_web_port(config[CONF_DISPLAY_WEB_PORT]))
        cg.add_define("USE_NIBE_DISPLAY_WEB")  # compiles nibe_web.cpp in
    cg.add(var.set_d4_reply(config[CONF_D4_REPLY]))
    cg.add(var.set_d4_tail(config[CONF_D4_TAIL]))
    if CONF_D4_TIME_ID in config:
        clock = await cg.get_variable(config[CONF_D4_TIME_ID])
        cg.add(var.set_time_source(clock))
    if CONF_REQUEST_BYTE in config:
        cg.add(var.set_request_byte(config[CONF_REQUEST_BYTE]))
    if CONF_REPORT_SETPOINT_BYTE in config:
        cg.add(var.set_report_setpoint_byte(config[CONF_REPORT_SETPOINT_BYTE]))
    cg.add(var.set_temp_probe(config[CONF_TEMP_PROBE]))
    cg.add(var.set_probe_volunteer(config[CONF_TEMP_PROBE_VOLUNTEER],
                                   config[CONF_TEMP_PROBE_VOLUNTEER_PERIOD_MS]))
    cg.add(var.set_log_level(config[CONF_NIBE_LOG_LEVEL]))

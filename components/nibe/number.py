import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import number
from esphome.const import CONF_ID, CONF_INITIAL_VALUE, CONF_MAX_VALUE, CONF_MIN_VALUE, CONF_STEP

from . import CONF_NIBE_ID, NibeBus, nibe_ns

CODEOWNERS = ["@mans"]
DEPENDENCIES = ["nibe", "number"]

CONF_KNOB = "knob"  # true: the front-panel knob placement number
CONF_REGISTER_ADDRESS = "register_address"  # true: pins the 0x72 read target for the read button
CONF_PROBE_TEMP = "probe_temp"  # true: RE 10 actual room temperature, degrees C (0.1 step)

# Front-panel knob: value = placement (u8); control() queues [KEY_KNOB, placement, 0, 0] (commands.md).
# data[1] carries the placement where keys/requests relay the system byte.
#
# UNVERIFIED (hypotheses.md): the 0x03 id and the placement coding;
# the 0xC0/0x0B forum map belongs to another product line — rejected.
#
# Emulator role required; no readback exists — the published state is the optimistic echo.
NibeKnobNumber = nibe_ns.class_("NibeKnobNumber", number.Number, cg.Component)

# Register-address number: value = the register the read button probes with
# a 0x72 `05 <reg>` frame (commands.md "Register scheme"). No wire traffic by itself.
NibeRegisterNumber = nibe_ns.class_("NibeRegisterNumber", number.Number, cg.Component)

# Actual room temperature for the RE 10 report. control() records integer tenths on the hub;
# the report query converts them with the empirical LOWER-BRANCH inverse in nibe_codec and
# emits big-endian count bytes. Out-of-range temperatures suppress the report. Each real
# change increments the hub version so the next scheduling opportunity bypasses the period.
NibeProbeNumber = nibe_ns.class_("NibeProbeNumber", number.Number, cg.Component)


def _validate(config):
    picked = [k for k in (CONF_KNOB, CONF_REGISTER_ADDRESS, CONF_PROBE_TEMP) if k in config]
    if len(picked) != 1:
        raise cv.Invalid(f"specify exactly one of knob, register_address, probe_temp (got {picked})")
    if CONF_PROBE_TEMP in config:
        initial = config[CONF_INITIAL_VALUE]
        if not config[CONF_MIN_VALUE] <= initial <= config[CONF_MAX_VALUE]:
            raise cv.Invalid(
                f"initial_value {initial} is outside the number range "
                f"{config[CONF_MIN_VALUE]}..{config[CONF_MAX_VALUE]}"
            )
    return config


SCHEMA_COMMON = {
    cv.GenerateID(CONF_NIBE_ID): cv.use_id(NibeBus),
    cv.Required(CONF_MIN_VALUE): cv.float_,
    cv.Required(CONF_MAX_VALUE): cv.float_,
    cv.Optional(CONF_STEP, default=1): cv.positive_float,
}


def _schema(cls, mode):
    return cv.All(
        number.number_schema(cls)
        .extend(SCHEMA_COMMON)
        .extend(mode)
        .extend(cv.COMPONENT_SCHEMA),
        _validate,
    )


CONFIG_SCHEMA = cv.Any(
    _schema(NibeKnobNumber, {cv.Required(CONF_KNOB): True}),
    _schema(NibeRegisterNumber, {cv.Required(CONF_REGISTER_ADDRESS): True}),
    _schema(
        NibeProbeNumber,
        {
            cv.Required(CONF_PROBE_TEMP): True,
            cv.Optional(CONF_INITIAL_VALUE, default=18.0): cv.float_range(min=-79.0, max=88.7),
        },
    ),
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])  # the matched cv.Any branch declared the class
    await cg.register_component(var, config)
    await number.register_number(
        var,
        config,
        min_value=config[CONF_MIN_VALUE],
        max_value=config[CONF_MAX_VALUE],
        step=config[CONF_STEP],
    )

    hub = await cg.get_variable(config[CONF_NIBE_ID])
    cg.add(var.set_hub(hub))
    if CONF_PROBE_TEMP in config:
        cg.add(hub.set_probe_temp_tenths(int(round(config[CONF_INITIAL_VALUE] * 10))))

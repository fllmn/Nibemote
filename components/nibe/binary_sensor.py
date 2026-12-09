import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC

from . import CONF_NIBE_ID, NibeBus

CODEOWNERS = ["@mans"]
DEPENDENCIES = ["nibe", "binary_sensor"]

CONF_POLLED = "polled"
CONF_SYMBOL = "symbol"

# Python-facing row-1 symbol names -> the C++ SymbolFlag enum in nibe_codec.h. Keep this table in
# step with SYMBOL_BITS; the mask is built by nibe::symbol_mask so the enum stays one source.
SYMBOLS = {
    "compressor_running": "SYM_COMPRESSOR_RUNNING",
    "fan_speed_a": "SYM_FAN_A",
    "fan_speed_b": "SYM_FAN_B",
    "hot_water": "SYM_HOT_WATER",
    "hot_water_a": "SYM_HOT_WATER_A",
    "hot_water_b": "SYM_HOT_WATER_B",
    "pump": "SYM_PUMP",
    "heating": "SYM_HEATING",
    "defrost": "SYM_DEFROST",
}


def _validate(config):
    picked = [k for k in (CONF_POLLED, CONF_SYMBOL) if k in config]
    if len(picked) != 1:
        raise cv.Invalid(f"specify exactly one of polled, symbol (got {picked})")
    if CONF_POLLED in config and not config[CONF_POLLED]:
        raise cv.Invalid("polled must be true when specified")
    return config


CONFIG_SCHEMA = cv.All(
    binary_sensor.binary_sensor_schema(entity_category=ENTITY_CATEGORY_DIAGNOSTIC)
    .extend(
        {
            cv.GenerateID(CONF_NIBE_ID): cv.use_id(NibeBus),
            # on while the master polls our display address (off after ~5 s silence)
            cv.Optional(CONF_POLLED): cv.boolean,
            # one decoded row-1 annunciator from nibe_codec.h's SymbolFlag
            cv.Optional(CONF_SYMBOL): cv.one_of(*SYMBOLS, lower=True),
        }
    ),
    _validate,
)


async def to_code(config):
    var = await binary_sensor.new_binary_sensor(config)

    hub = await cg.get_variable(config[CONF_NIBE_ID])
    if CONF_SYMBOL in config:
        flag = SYMBOLS[config[CONF_SYMBOL]]
        cg.add(
            hub.attach_symbol(
                var,
                cg.RawExpression(
                    f"esphome::nibe::symbol_mask(esphome::nibe::SymbolFlag::{flag})"
                ),
            )
        )
    else:
        cg.add(hub.attach_polled(var))

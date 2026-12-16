"""TMC5160 stepper driver over SPI, driven through the chip's internal ramp generator."""

from esphome import automation
import esphome.codegen as cg
from esphome.components import spi, stepper
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DEPENDENCIES = ["spi"]

CONF_HOLD_CURRENT = "hold_current"
CONF_IHOLDDELAY = "iholddelay"
CONF_RSENSE = "rsense"
CONF_RUN_CURRENT = "run_current"
CONF_TPOWERDOWN = "tpowerdown"
CONF_TPWM_THRESHOLD = "tpwm_threshold"

validate_current = cv.All(cv.current, cv.positive_float)

tmc5160_ns = cg.esphome_ns.namespace("tmc5160")
TMC5160 = tmc5160_ns.class_("TMC5160", stepper.Stepper, cg.Component, spi.SPIDevice)

CONFIG_SCHEMA = (
    stepper.STEPPER_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(TMC5160),
            cv.Required(CONF_RUN_CURRENT): validate_current,
            cv.Optional(CONF_HOLD_CURRENT): validate_current,
            cv.Optional(CONF_RSENSE, default=0.075): cv.All(
                cv.resistance, cv.float_range(min=0, min_included=False)
            ),
            cv.Optional(CONF_IHOLDDELAY, default=6): cv.int_range(0, 255),
            cv.Optional(CONF_TPOWERDOWN, default=10): cv.int_range(0, 255),
            # Velocity (full steps/s) below which StealthChop replaces spreadCycle.
            cv.Optional(CONF_TPWM_THRESHOLD, default=1.4): cv.All(cv.positive_float),
        }
    )
    .extend(spi.spi_device_schema(cs_pin_required=True, default_mode="MODE3"))
    .extend(cv.COMPONENT_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = spi.final_validate_device_schema(
    "tmc5160", require_miso=True, require_mosi=True
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await stepper.register_stepper(var, config)
    await spi.register_spi_device(var, config)

    for key, setter in (
        (CONF_RSENSE, var.set_rsense),
        (CONF_RUN_CURRENT, var.set_initial_run_current),
        (CONF_HOLD_CURRENT, var.set_initial_hold_current),
        (CONF_IHOLDDELAY, var.set_iholddelay),
        (CONF_TPOWERDOWN, var.set_tpowerdown),
        (CONF_TPWM_THRESHOLD, var.set_tpwm_threshold),
    ):
        if (value := config.get(key)) is not None:
            cg.add(setter(value))


_ID_SCHEMA = cv.Schema({cv.Required(CONF_ID): cv.use_id(TMC5160)})

automation.register_apply_action(
    "tmc5160.stop",
    automation.maybe_simple_id(_ID_SCHEMA),
    automation.ApplyCall("stop_motion()"),
)
for _name, _enabled in (("enable", "true"), ("disable", "false")):
    automation.register_apply_action(
        f"tmc5160.{_name}",
        automation.maybe_simple_id(_ID_SCHEMA),
        automation.ApplyCall(f"set_motor_enabled({_enabled})"),
    )

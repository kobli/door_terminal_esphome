"""Smart door terminal: keypad codes, latch, backlight and access log over MQTT."""

from esphome import pins
import esphome.codegen as cg
from esphome.components import esp32, key_provider, output, time
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_TIME_ID
from esphome.core import CORE
import esphome.final_validate as fv

DEPENDENCIES = ["esp32", "mqtt"]
AUTO_LOAD = ["json", "key_provider", "output"]

CONF_KEYPAD_ID = "keypad_id"
CONF_LATCH_PIN = "latch_pin"
CONF_BACKLIGHT = "backlight"
CONF_KEYS = "keys"
CONF_GUEST_KEYS = "guest_keys"
CONF_ENTER_KEY = "enter_key"
CONF_LOG_RECORDS = "log_records"

TOPIC_ROOT = "smartlock"
RECORDS_PER_SECTOR = 64  # 64 bytes each in a 4096-byte flash sector

door_terminal_ns = cg.esphome_ns.namespace("door_terminal")
DoorTerminal = door_terminal_ns.class_("DoorTerminal", cg.Component)


def _digits(value):
    value = cv.string_strict(value)
    if not value or not value.isdigit() or len(set(value)) != len(value):
        raise cv.Invalid("Must be a list of different digits, e.g. '1234'")
    return value


def _log_records(value):
    value = cv.positive_int(value)
    if value % RECORDS_PER_SECTOR or value < 2 * RECORDS_PER_SECTOR:
        raise cv.Invalid(f"Must be a multiple of {RECORDS_PER_SECTOR} and at least {2 * RECORDS_PER_SECTOR}")
    return value


def _guest_keys_exist(config):
    if missing := set(config[CONF_GUEST_KEYS]) - set(config[CONF_KEYS]):
        raise cv.Invalid(f"Guest keys not on the keypad: {', '.join(sorted(missing))}")
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(DoorTerminal),
            cv.Required(CONF_KEYPAD_ID): cv.use_id(key_provider.KeyProvider),
            cv.Required(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
            cv.Required(CONF_LATCH_PIN): pins.internal_gpio_output_pin_schema,
            cv.Optional(CONF_BACKLIGHT): cv.use_id(output.FloatOutput),
            cv.Optional(CONF_KEYS, default="0123456789"): _digits,
            cv.Optional(CONF_GUEST_KEYS, default="1234"): _digits,
            cv.Optional(CONF_ENTER_KEY, default=True): cv.boolean,
            # Space for this many records; up to 64 fewer are available. Changing it needs a USB flash.
            cv.Optional(CONF_LOG_RECORDS, default=4096): _log_records,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _guest_keys_exist,
    cv.only_on_esp32,
)


def _final_validate(config):
    full = fv.full_config.get()
    topic = f"{TOPIC_ROOT}/{CORE.name}"
    if full["mqtt"]["topic_prefix"] != topic:
        raise cv.Invalid(f"mqtt: topic_prefix must be '{topic}'")
    # The keypad component writes every pressed key to the debug log, which would reveal codes.
    if full["mqtt"].get("log_topic"):
        raise cv.Invalid("mqtt: set 'log_topic: null', logs must not be sent over MQTT")
    logger = full.get("logger")
    if logger is not None:
        level = logger.get("logs", {}).get("matrix_keypad", logger["level"])
        if level not in ("NONE", "ERROR", "WARN", "INFO"):
            raise cv.Invalid(
                "logger: set 'logs: {matrix_keypad: INFO}', the debug log would contain the codes"
            )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    esp32.add_partition("doorlog", 0x40, 0x00, config[CONF_LOG_RECORDS] * 64)

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_identity(CORE.name, CORE.friendly_name or CORE.name))
    cg.add(var.set_keypad(await cg.get_variable(config[CONF_KEYPAD_ID])))
    cg.add(var.set_time(await cg.get_variable(config[CONF_TIME_ID])))
    cg.add(var.set_latch_pin(await cg.gpio_pin_expression(config[CONF_LATCH_PIN])))
    if CONF_BACKLIGHT in config:
        cg.add(var.set_backlight(await cg.get_variable(config[CONF_BACKLIGHT])))
    cg.add(var.set_keys(config[CONF_KEYS]))
    cg.add(var.set_guest_keys(config[CONF_GUEST_KEYS]))
    cg.add(var.set_enter_key(config[CONF_ENTER_KEY]))

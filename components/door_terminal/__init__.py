"""Smart door terminal: keypad codes, latch, backlight and access log, with a web page and MQTT."""

import gzip
import json
from pathlib import Path

from esphome import pins
import esphome.codegen as cg
from esphome.components import esp32, output, socket, time, web_server_base, web_server_idf
from esphome.components.web_server_base import CONF_WEB_SERVER_BASE_ID
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_TIME_ID
from esphome.core import CORE
import esphome.final_validate as fv

DEPENDENCIES = ["esp32", "mqtt", "wifi"]
AUTO_LOAD = ["json", "output", "socket", "web_server_base"]

CONF_KEYPAD = "keypad"
CONF_ROWS = "rows"
CONF_COLUMNS = "columns"
CONF_DEBOUNCE_TIME = "debounce_time"
CONF_LATCH_PIN = "latch_pin"
CONF_BACKLIGHT = "backlight"
CONF_KEYS = "keys"
CONF_GUEST_KEYS = "guest_keys"
CONF_ENTER_KEY = "enter_key"
CONF_LOG_RECORDS = "log_records"
CONF_BUTTON_PIN = "button_pin"
CONF_LED_PIN = "led_pin"
CONF_HOTSPOT_PASSWORD = "hotspot_password"
CONF_WEB_ID = "web_id"

RECORDS_PER_SECTOR = 64  # 64 bytes each in a 4096-byte flash sector

door_terminal_ns = cg.esphome_ns.namespace("door_terminal")
DoorTerminal = door_terminal_ns.class_("DoorTerminal", cg.Component)
DoorWeb = door_terminal_ns.class_("DoorWeb", cg.Component)


def _digits(value):
    value = cv.string_strict(value)
    if not value or not value.isdigit() or len(set(value)) != len(value):
        raise cv.Invalid("Must be a list of different digits, e.g. '1234'")
    return value


def _keypad(config):
    keys, count = config[CONF_KEYS], len(config[CONF_ROWS]) * len(config[CONF_COLUMNS])
    if len(keys) != count or len(set(keys)) != count:
        raise cv.Invalid(f"keys: {count} different ones are needed, row by row", path=[CONF_KEYS])
    if count > 32:
        raise cv.Invalid("At most 32 keys are possible")
    if any(pin["inverted"] for pin in config[CONF_ROWS] + config[CONF_COLUMNS]):
        raise cv.Invalid("Keypad pins cannot be inverted")
    return config


KEYPAD_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(CONF_ROWS): cv.All(cv.ensure_list(pins.internal_gpio_output_pin_schema), cv.Length(min=1)),
            cv.Required(CONF_COLUMNS): cv.All(
                cv.ensure_list(pins.internal_gpio_input_pullup_pin_schema), cv.Length(min=1)
            ),
            cv.Required(CONF_KEYS): cv.string_strict,
            cv.Optional(CONF_DEBOUNCE_TIME, default="20ms"): cv.positive_time_period_milliseconds,
        }
    ),
    _keypad,
)


def _log_records(value):
    value = cv.positive_int(value)
    if value % RECORDS_PER_SECTOR or value < 2 * RECORDS_PER_SECTOR:
        raise cv.Invalid(f"Must be a multiple of {RECORDS_PER_SECTOR} and at least {2 * RECORDS_PER_SECTOR}")
    return value


def _guest_keys_exist(config):
    config.setdefault(CONF_GUEST_KEYS, config[CONF_KEYS])
    if missing := set(config[CONF_GUEST_KEYS]) - set(config[CONF_KEYS]):
        raise cv.Invalid(f"Guest keys not on the keypad: {', '.join(sorted(missing))}")
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(DoorTerminal),
            cv.Required(CONF_KEYPAD): KEYPAD_SCHEMA,
            cv.Required(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
            cv.GenerateID(CONF_WEB_ID): cv.declare_id(DoorWeb),
            cv.GenerateID(CONF_WEB_SERVER_BASE_ID): cv.use_id(web_server_base.WebServerBase),
            # Whether the relay switches on HIGH or LOW is chosen on the page, not with "inverted".
            cv.Required(CONF_LATCH_PIN): pins.internal_gpio_output_pin_schema,
            # Release after 3 s: setup hotspot. After 10 s: factory reset.
            cv.Required(CONF_BUTTON_PIN): pins.internal_gpio_input_pullup_pin_schema,
            # LED on the board: shows what releasing the button would do, and the state of hotspot and Wi-Fi
            cv.Optional(CONF_LED_PIN): pins.internal_gpio_output_pin_schema,
            # Of the hotspot before the first setup; later it is the password of the page.
            cv.Required(CONF_HOTSPOT_PASSWORD): cv.All(cv.string_strict, cv.Length(min=8, max=63)),
            cv.Optional(CONF_BACKLIGHT): cv.use_id(output.FloatOutput),
            cv.Optional(CONF_KEYS, default="0123456789"): _digits,
            cv.Optional(CONF_GUEST_KEYS): _digits,  # default: all keys
            cv.Optional(CONF_ENTER_KEY, default=True): cv.boolean,
            # Space for this many records; up to 64 fewer are available. Changing it needs a USB flash.
            cv.Optional(CONF_LOG_RECORDS, default=4096): _log_records,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _guest_keys_exist,
    cv.only_on_esp32,
    web_server_idf.consume_ssl_sockets,
    socket.consume_sockets(1, "door_terminal", socket.SocketType.UDP),
)


def _final_validate(config):
    full = fv.full_config.get()
    mqtt, wifi = full["mqtt"], full["wifi"]
    # Everything personal is set on the page and applied before the network starts.
    if mqtt["enable_on_boot"] or not mqtt.get("tls"):
        raise cv.Invalid("mqtt: set 'enable_on_boot: false' and 'tls: true'; the broker is configured on the web page")
    if wifi["enable_on_boot"] or wifi.get("networks") or "ap" not in wifi:
        raise cv.Invalid("wifi: set 'enable_on_boot: false' and 'ap: {}', without a network; it is configured on the web page")
    for other in ("web_server", "captive_portal", "ota"):
        if other in full:
            raise cv.Invalid(f"{other}: remove it, it would offer access past the login of the web page")
    if config[CONF_LATCH_PIN]["inverted"]:
        raise cv.Invalid("latch_pin: remove 'inverted', the type of the relay is chosen on the web page")
    if full["mqtt"].get("log_topic"):
        raise cv.Invalid("mqtt: set 'log_topic: null', logs must not be sent over MQTT")
    logger = full.get("logger")
    if logger is not None:
        if logger.get("logs", {}).get("wifi", logger["level"]) not in ("NONE", "ERROR", "WARN", "INFO"):
            raise cv.Invalid("logger: set 'logs: {wifi: INFO}', a higher level shows the password of the hotspot")
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


def _web_page():
    folder = Path(__file__).parent / "web"
    page = (folder / "index.html").read_text(encoding="utf-8")
    start, end = page.index("/*TIMEZONES*/"), page.index("/*END*/")
    page = page[:start] + (folder / "timezones.json").read_text(encoding="utf-8").strip() + page[end + len("/*END*/") :]
    return gzip.compress(page.encode(), 9, mtime=0)


# What is printed on common ESP32 boards
LABELS = {16: "RX2 / D16", 17: "TX2 / D17"}


def _pins(config, full):
    """The real pins for the installation note, so it cannot differ from the firmware."""

    def pin(conf, **extra):
        return {"gpio": conf["number"], "label": LABELS.get(conf["number"], f"D{conf['number']}")} | extra

    pad = config[CONF_KEYPAD]
    keys, width = pad[CONF_KEYS], len(pad[CONF_COLUMNS])
    result = {
        "latch": pin(config[CONF_LATCH_PIN]),
        "rows": [pin(row, keys=keys[i * width : (i + 1) * width]) for i, row in enumerate(pad[CONF_ROWS])],
        "columns": [pin(column, keys=keys[i::width]) for i, column in enumerate(pad[CONF_COLUMNS])],
    }
    for out in full.get("output", []):
        if out[CONF_ID] == config.get(CONF_BACKLIGHT) and "pin" in out:
            result["backlight"] = pin(out["pin"])
    return result


async def to_code(config):
    esp32.add_partition("doorlog", 0x40, 0x00, config[CONF_LOG_RECORDS] * 64)

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    keypad = config[CONF_KEYPAD]
    for row in keypad[CONF_ROWS]:
        cg.add(var.add_keypad_row(await cg.gpio_pin_expression(row)))
    for column in keypad[CONF_COLUMNS]:
        cg.add(var.add_keypad_column(await cg.gpio_pin_expression(column)))
    cg.add(var.set_keypad_keys(keypad[CONF_KEYS]))
    cg.add(var.set_keypad_debounce(keypad[CONF_DEBOUNCE_TIME]))
    cg.add(var.set_time(await cg.get_variable(config[CONF_TIME_ID])))
    cg.add(var.set_latch_pin(await cg.gpio_pin_expression(config[CONF_LATCH_PIN])))
    cg.add(var.set_button_pin(await cg.gpio_pin_expression(config[CONF_BUTTON_PIN])))
    if CONF_LED_PIN in config:
        cg.add(var.set_led_pin(await cg.gpio_pin_expression(config[CONF_LED_PIN])))
    cg.add(var.set_hotspot_password(config[CONF_HOTSPOT_PASSWORD]))
    cg.add(var.set_pins(json.dumps(_pins(config, CORE.config), separators=(",", ":"))))

    web = cg.new_Pvariable(config[CONF_WEB_ID], await cg.get_variable(config[CONF_WEB_SERVER_BASE_ID]))
    await cg.register_component(web, {})
    cg.add(var.set_web(web))
    page = _web_page()
    cg.extern_progmem_array("esphome::door_terminal::WEB_PAGE", cg.uint8, list(page))
    cg.add_global(cg.RawStatement(f"const size_t esphome::door_terminal::WEB_PAGE_SIZE = {len(page)};"))
    cg.add_define("USE_WEBSERVER_AUTH")
    cg.add_define("USE_WEBSERVER_AUTH_DIGEST")
    # The terminal makes its own certificate.
    esp32.require_mbedtls_ecp()
    esp32.add_idf_sdkconfig_option("CONFIG_MBEDTLS_X509_CREATE_C", True)
    esp32.add_idf_sdkconfig_option("CONFIG_MBEDTLS_X509_CRT_WRITE_C", True)
    # Buffers only while they are used: about 40 KB less for every secure connection
    esp32.add_idf_sdkconfig_option("CONFIG_MBEDTLS_DYNAMIC_BUFFER", True)
    # A new firmware has to prove itself, see DoorTerminal::loop(). ESPHome offers this only with its own updates.
    esp32.add_idf_sdkconfig_option("CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE", True)
    cg.add_define("USE_OTA_ROLLBACK")
    # See __wrap_esp_mqtt_client_init() in door_terminal.cpp
    cg.add_build_flag("-Wl,--wrap=esp_mqtt_client_init")

    if CONF_BACKLIGHT in config:
        cg.add(var.set_backlight(await cg.get_variable(config[CONF_BACKLIGHT])))
    cg.add(var.set_keys(config[CONF_KEYS]))
    cg.add(var.set_guest_keys(config[CONF_GUEST_KEYS]))
    cg.add(var.set_enter_key(config[CONF_ENTER_KEY]))

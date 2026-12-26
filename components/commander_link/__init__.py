"""Talk to an Enhance Auto S3XY Commander over Bluetooth, the way a phone does."""

import esphome.codegen as cg
from esphome.components import (
    esp32_ble,
    esp32_ble_client,
    esp32_ble_tracker,
    number,
    select,
    sensor,
    switch,
    text_sensor,
)
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_MAC_ADDRESS

DEPENDENCIES = ["esp32_ble_tracker"]
AUTO_LOAD = [
    "esp32_ble_client",
    "number",
    "select",
    "sensor",
    "switch",
    "text_sensor",
]

commander_link_ns = cg.esphome_ns.namespace("commander_link")
CommanderLink = commander_link_ns.class_(
    "CommanderLink", esp32_ble_client.BLEClientBase
)

# Option -> (entity type, setter). All entities are defined in the package YAML.
ENTITIES = {
    "level_sensor": (sensor.Sensor, "set_level_sensor"),
    "battery_sensor": (sensor.Sensor, "set_battery_sensor"),
    "status_sensor": (text_sensor.TextSensor, "set_status_sensor"),
    "level_select": (select.Select, "set_level_select"),
    "hold_switch": (switch.Switch, "set_hold_switch"),
    "interval_number": (number.Number, "set_interval_number"),
}

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(CommanderLink),
            cv.Optional(CONF_MAC_ADDRESS): cv.mac_address,
            **{cv.Optional(key): cv.use_id(kind) for key, (kind, _) in ENTITIES.items()},
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(esp32_ble_tracker.ESP_BLE_DEVICE_SCHEMA),
    esp32_ble.consume_connection_slots(1, "commander_link"),
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await esp32_ble_tracker.register_client(var, config)
    if CONF_MAC_ADDRESS in config:
        cg.add(var.set_fixed_address(config[CONF_MAC_ADDRESS].as_hex))
    for key, (_, setter) in ENTITIES.items():
        if key in config:
            cg.add(getattr(var, setter)(await cg.get_variable(config[key])))

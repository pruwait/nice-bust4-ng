import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_TYPE

from . import CONF_NICE_T4_ID, NiceT4Hub, nice_t4_ns

DEPENDENCIES = ["nice_t4"]

NiceT4TextSensor = nice_t4_ns.class_(
    "NiceT4TextSensor", text_sensor.TextSensor, cg.Component
)

TEXT_SENSOR_TYPES = {
    "status": 0,  # состояние ворот: open, closed, opening, closing, stopped, partial
    "last_event": 1,  # последний принятый кадр события (hex), для отладки
    "model_name": 2,  # продукт из опроса привода
    "fw_version": 3,  # версия прошивки привода
    "manufacturer": 4,
    "automation_type": 5,  # sliding, sectional, swing, barrier, up_and_over
    "menu_json": 6,  # компактный JSON: тип, продукт, прошивка, поддерживаемые команды, число регистров
    "discovery": 7,  # состояние опроса при включении: searching, ready, failed
}
# Типы из плана, которых ещё нет
PLANNED_TYPES = ("error", "capabilities")


def validate_type(value):
    value = cv.string(value).lower()
    if value in PLANNED_TYPES:
        raise cv.Invalid(
            f"Тип '{value}' ещё не реализован. Доступны: {', '.join(TEXT_SENSOR_TYPES)}"
        )
    return cv.enum(TEXT_SENSOR_TYPES, lower=True)(value)


CONFIG_SCHEMA = (
    text_sensor.text_sensor_schema(NiceT4TextSensor)
    .extend(
        {
            cv.GenerateID(CONF_NICE_T4_ID): cv.use_id(NiceT4Hub),
            cv.Required(CONF_TYPE): validate_type,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_NICE_T4_ID])
    var = cg.new_Pvariable(config[CONF_ID], hub, config[CONF_TYPE])
    await cg.register_component(var, config)
    await text_sensor.register_text_sensor(var, config)

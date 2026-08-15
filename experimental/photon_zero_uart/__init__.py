import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import uart
from esphome.const import CONF_ID

DEPENDENCIES = ["uart"]

CONF_RESPONSE_TIMEOUT = "response_timeout"
CONF_MAX_LINE_LENGTH = "max_line_length"

photon_zero_uart_ns = cg.esphome_ns.namespace("photon_zero_uart")
PhotonZeroUART = photon_zero_uart_ns.class_(
    "PhotonZeroUART", cg.Component, uart.UARTDevice
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(PhotonZeroUART),
            cv.Optional(
                CONF_RESPONSE_TIMEOUT, default="5s"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(
                CONF_MAX_LINE_LENGTH, default=512
            ): cv.int_range(min=32, max=2048),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)

    cg.add(var.set_response_timeout(config[CONF_RESPONSE_TIMEOUT]))
    cg.add(var.set_max_line_length(config[CONF_MAX_LINE_LENGTH]))

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import photon_sd_card, tinyusb
from esphome.components.esp32 import add_idf_sdkconfig_option
from esphome.const import CONF_ID

DEPENDENCIES = ["esp32", "tinyusb", "photon_sd_card"]

CONF_SD_CARD_ID = "sd_card_id"
CONF_RECONNECT_DELAY = "reconnect_delay"
CONF_MSC_BUFFER_SIZE = "msc_buffer_size"
CONF_READ_MONITOR = "read_monitor"
CONF_READ_ACTIVITY_TIMEOUT = "read_activity_timeout"
CONF_READ_SESSION_TIMEOUT = "read_session_timeout"
CONF_READ_LOG_INTERVAL = "read_log_interval"
CONF_LOG_INDIVIDUAL_READS = "log_individual_reads"

# ESPHome 2026.7 validates that tinyusb has at least one class component.
# Register this external component as the MSC class provider.
if "photon_usb_msc" not in tinyusb._USB_CLASS_COMPONENTS:
    tinyusb._USB_CLASS_COMPONENTS = (
        *tinyusb._USB_CLASS_COMPONENTS,
        "photon_usb_msc",
    )

photon_usb_msc_ns = cg.esphome_ns.namespace(
    "photon_usb_msc")
PhotonUSBMSC = photon_usb_msc_ns.class_(
    "PhotonUSBMSC", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID():
            cv.declare_id(PhotonUSBMSC),
        cv.Required(CONF_SD_CARD_ID):
            cv.use_id(
                photon_sd_card.PhotonSDCard),
        cv.Optional(
            CONF_RECONNECT_DELAY,
            default="2s"):
            cv.positive_time_period_milliseconds,
        cv.Optional(
            CONF_MSC_BUFFER_SIZE,
            default=8192):
            cv.int_range(min=512, max=8192),
        cv.Optional(
            CONF_READ_MONITOR,
            default=True):
            cv.boolean,
        cv.Optional(
            CONF_READ_ACTIVITY_TIMEOUT,
            default="2s"):
            cv.positive_time_period_milliseconds,
        cv.Optional(
            CONF_READ_SESSION_TIMEOUT,
            default="60s"):
            cv.positive_time_period_milliseconds,
        cv.Optional(
            CONF_READ_LOG_INTERVAL,
            default="5s"):
            cv.positive_time_period_milliseconds,
        cv.Optional(
            CONF_LOG_INDIVIDUAL_READS,
            default=False):
            cv.boolean,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    add_idf_sdkconfig_option(
        "CONFIG_TINYUSB_MSC_ENABLED", True)
    add_idf_sdkconfig_option(
        "CONFIG_TINYUSB_MSC_BUFSIZE",
        config[CONF_MSC_BUFFER_SIZE],
    )

    if config[CONF_READ_MONITOR]:
        cg.add_define(
            "USE_PHOTON_USB_MSC_READ_MONITOR")
        cg.add_build_flag(
            "-Wl,--wrap=tud_msc_read10_cb")

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    sd_card = await cg.get_variable(
        config[CONF_SD_CARD_ID])
    cg.add(var.set_sd_card(sd_card))
    cg.add(
        var.set_reconnect_delay(
            config[CONF_RECONNECT_DELAY]))
    cg.add(
        var.set_read_monitor_enabled(
            config[CONF_READ_MONITOR]))
    cg.add(
        var.set_read_activity_timeout(
            config[CONF_READ_ACTIVITY_TIMEOUT]))
    cg.add(
        var.set_read_session_timeout(
            config[CONF_READ_SESSION_TIMEOUT]))
    cg.add(
        var.set_read_log_interval(
            config[CONF_READ_LOG_INTERVAL]))
    cg.add(
        var.set_log_individual_reads(
            config[CONF_LOG_INDIVIDUAL_READS]))

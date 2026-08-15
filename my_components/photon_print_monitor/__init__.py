import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.components import (
    photon_pw0_analyzer,
    photon_sd_card,
    photon_usb_msc,
)

DEPENDENCIES = [
    "photon_sd_card",
    "photon_usb_msc",
    "photon_pw0_analyzer",
]

CONF_SD_CARD_ID = "sd_card_id"
CONF_USB_MSC_ID = "usb_msc_id"
CONF_PW0_ANALYZER_ID = "pw0_analyzer_id"
CONF_BURST_GAP = "burst_gap"
CONF_MAX_BURST_DURATION = "max_burst_duration"
CONF_MIN_LAYER_BYTES = "min_layer_bytes"
CONF_MAX_BURST_READS = "max_burst_reads"
CONF_DOMINANCE_PERCENT = "dominance_percent"
CONF_PAUSE_FACTOR = "pause_factor"

photon_print_monitor_ns = cg.esphome_ns.namespace("photon_print_monitor")
PhotonPrintMonitor = photon_print_monitor_ns.class_(
    "PhotonPrintMonitor", cg.Component
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(PhotonPrintMonitor),
        cv.Required(CONF_SD_CARD_ID): cv.use_id(
            photon_sd_card.PhotonSDCard
        ),
        cv.Required(CONF_USB_MSC_ID): cv.use_id(
            photon_usb_msc.PhotonUSBMSC
        ),
        cv.Required(CONF_PW0_ANALYZER_ID): cv.use_id(
            photon_pw0_analyzer.PhotonPW0Analyzer
        ),
        cv.Optional(CONF_BURST_GAP, default="1s"):
            cv.positive_time_period_milliseconds,
        cv.Optional(CONF_MAX_BURST_DURATION, default="2s"):
            cv.positive_time_period_milliseconds,
        cv.Optional(CONF_MIN_LAYER_BYTES, default=512):
            cv.int_range(min=128, max=65536),
        cv.Optional(CONF_MAX_BURST_READS, default=96):
            cv.int_range(min=8, max=255),
        cv.Optional(CONF_DOMINANCE_PERCENT, default=55):
            cv.int_range(min=40, max=100),
        cv.Optional(CONF_PAUSE_FACTOR, default=1.8):
            cv.float_range(min=1.2, max=5.0),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    sd = await cg.get_variable(config[CONF_SD_CARD_ID])
    usb = await cg.get_variable(config[CONF_USB_MSC_ID])
    analyzer = await cg.get_variable(config[CONF_PW0_ANALYZER_ID])

    cg.add(var.set_sd_card(sd))
    cg.add(var.set_usb_msc(usb))
    cg.add(var.set_analyzer(analyzer))
    cg.add(var.set_burst_gap(config[CONF_BURST_GAP]))
    cg.add(var.set_max_burst_duration(config[CONF_MAX_BURST_DURATION]))
    cg.add(var.set_min_layer_bytes(config[CONF_MIN_LAYER_BYTES]))
    cg.add(var.set_max_burst_reads(config[CONF_MAX_BURST_READS]))
    cg.add(var.set_dominance_percent(config[CONF_DOMINANCE_PERCENT]))
    cg.add(var.set_pause_factor(config[CONF_PAUSE_FACTOR]))

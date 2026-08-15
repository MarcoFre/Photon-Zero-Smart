import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.components import photon_sd_card

DEPENDENCIES = ["photon_sd_card"]

CONF_SD_CARD_ID = "sd_card_id"
CONF_FILE_NAME = "file_name"
CONF_AUTO_ANALYZE = "auto_analyze"
CONF_RESCAN_INTERVAL = "rescan_interval"
CONF_PROFILE_WIDTH = "profile_width"
CONF_PROFILE_HEIGHT = "profile_height"
CONF_PROJECTION = "projection"
CONF_MACHINE_OVERHEAD = "machine_overhead"
CONF_LOOP_BUDGET = "loop_budget"

photon_pw0_analyzer_ns = cg.esphome_ns.namespace("photon_pw0_analyzer")
PhotonPW0Analyzer = photon_pw0_analyzer_ns.class_("PhotonPW0Analyzer", cg.Component)
ProjectionMode = photon_pw0_analyzer_ns.enum("ProjectionMode")

PROJECTION_MODES = {
    "AUTO": ProjectionMode.AUTO,
    "X": ProjectionMode.X,
    "Y": ProjectionMode.Y,
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(PhotonPW0Analyzer),
        cv.Required(CONF_SD_CARD_ID): cv.use_id(photon_sd_card.PhotonSDCard),
        cv.Optional(CONF_FILE_NAME, default=""): cv.string_strict,
        cv.Optional(CONF_AUTO_ANALYZE, default=True): cv.boolean,
        cv.Optional(CONF_RESCAN_INTERVAL, default="30s"):
            cv.positive_time_period_milliseconds,
        cv.Optional(CONF_PROFILE_WIDTH, default=118):
            cv.int_range(min=32, max=240),
        cv.Optional(CONF_PROFILE_HEIGHT, default=110):
            cv.int_range(min=32, max=240),
        cv.Optional(CONF_PROJECTION, default="AUTO"):
            cv.enum(PROJECTION_MODES, upper=True),
        cv.Optional(CONF_MACHINE_OVERHEAD, default="660ms"):
            cv.positive_time_period_milliseconds,
        cv.Optional(CONF_LOOP_BUDGET, default="12ms"):
            cv.positive_time_period_milliseconds,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    sd = await cg.get_variable(config[CONF_SD_CARD_ID])
    cg.add(var.set_sd_card(sd))
    cg.add(var.set_file_name(config[CONF_FILE_NAME]))
    cg.add(var.set_auto_analyze(config[CONF_AUTO_ANALYZE]))
    cg.add(var.set_rescan_interval(config[CONF_RESCAN_INTERVAL]))
    cg.add(var.set_profile_width(config[CONF_PROFILE_WIDTH]))
    cg.add(var.set_profile_height(config[CONF_PROFILE_HEIGHT]))
    cg.add(var.set_projection_mode(config[CONF_PROJECTION]))
    cg.add(var.set_machine_overhead_ms(config[CONF_MACHINE_OVERHEAD]))
    cg.add(var.set_loop_budget_ms(config[CONF_LOOP_BUDGET]))

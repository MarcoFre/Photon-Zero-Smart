import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components.esp32 import (
    add_idf_sdkconfig_option,
    include_builtin_idf_component,
    require_fatfs,
    require_vfs_dir,
)
from esphome.const import CONF_ID

DEPENDENCIES = ["esp32"]

CONF_MOUNT_PATH = "mount_path"
CONF_MOSI_PIN = "mosi_pin"
CONF_MISO_PIN = "miso_pin"
CONF_CLK_PIN = "clk_pin"
CONF_CS_PIN = "cs_pin"
CONF_FREQUENCY = "frequency"
CONF_MAX_FILES = "max_files"
CONF_RETRY_INTERVAL = "retry_interval"
CONF_REFRESH_INTERVAL = "refresh_interval"

photon_sd_card_ns = cg.esphome_ns.namespace("photon_sd_card")
PhotonSDCard = photon_sd_card_ns.class_("PhotonSDCard", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(PhotonSDCard),
        cv.Optional(CONF_MOUNT_PATH, default="/sdcard"): cv.string_strict,
        cv.Optional(CONF_MOSI_PIN, default=1): cv.int_range(min=0, max=48),
        cv.Optional(CONF_MISO_PIN, default=3): cv.int_range(min=0, max=48),
        cv.Optional(CONF_CLK_PIN, default=2): cv.int_range(min=0, max=48),
        cv.Optional(CONF_CS_PIN, default=41): cv.int_range(min=0, max=48),
        cv.Optional(CONF_FREQUENCY, default=10000): cv.int_range(
            min=400, max=20000
        ),
        cv.Optional(CONF_MAX_FILES, default=8): cv.int_range(min=1, max=20),
        cv.Optional(CONF_RETRY_INTERVAL, default="15s"):
            cv.positive_time_period_milliseconds,
        cv.Optional(CONF_REFRESH_INTERVAL, default="30s"):
            cv.positive_time_period_milliseconds,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    require_fatfs()
    require_vfs_dir()

    add_idf_sdkconfig_option("CONFIG_VFS_SUPPORT_IO", True)
    add_idf_sdkconfig_option("CONFIG_VFS_SUPPORT_DIR", True)

    add_idf_sdkconfig_option("CONFIG_FATFS_LFN_NONE", False)
    add_idf_sdkconfig_option("CONFIG_FATFS_LFN_HEAP", True)
    add_idf_sdkconfig_option("CONFIG_FATFS_LFN_STACK", False)
    add_idf_sdkconfig_option("CONFIG_FATFS_MAX_LFN", 255)
    add_idf_sdkconfig_option("CONFIG_FATFS_API_ENCODING_UTF_8", True)
    add_idf_sdkconfig_option("CONFIG_FATFS_API_ENCODING_ANSI_OEM", False)

    include_builtin_idf_component("fatfs")
    include_builtin_idf_component("sdmmc")
    include_builtin_idf_component("esp_driver_spi")
    include_builtin_idf_component("esp_driver_sdspi")

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    cg.add(var.set_mount_path(config[CONF_MOUNT_PATH]))
    cg.add(var.set_mosi_pin(config[CONF_MOSI_PIN]))
    cg.add(var.set_miso_pin(config[CONF_MISO_PIN]))
    cg.add(var.set_clk_pin(config[CONF_CLK_PIN]))
    cg.add(var.set_cs_pin(config[CONF_CS_PIN]))
    cg.add(var.set_frequency_khz(config[CONF_FREQUENCY]))
    cg.add(var.set_max_files(config[CONF_MAX_FILES]))
    cg.add(var.set_retry_interval(config[CONF_RETRY_INTERVAL]))
    cg.add(var.set_refresh_interval(config[CONF_REFRESH_INTERVAL]))

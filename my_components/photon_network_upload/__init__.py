import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import photon_sd_card, photon_usb_msc
from esphome.components.esp32 import include_builtin_idf_component
from esphome.const import CONF_ID, CONF_PORT

DEPENDENCIES = ["network", "photon_sd_card", "photon_usb_msc"]

CONF_SD_CARD_ID = "sd_card_id"
CONF_USB_MSC_ID = "usb_msc_id"
CONF_MAX_UPLOAD_SIZE = "max_upload_size"
CONF_BUFFER_SIZE = "buffer_size"
CONF_UPLOAD_TOKEN = "upload_token"
CONF_OVERWRITE_EXISTING = "overwrite_existing"

photon_network_upload_ns = cg.esphome_ns.namespace("photon_network_upload")
PhotonNetworkUpload = photon_network_upload_ns.class_(
    "PhotonNetworkUpload", cg.Component
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(PhotonNetworkUpload),
        cv.Required(CONF_SD_CARD_ID):
            cv.use_id(photon_sd_card.PhotonSDCard),
        cv.Required(CONF_USB_MSC_ID):
            cv.use_id(photon_usb_msc.PhotonUSBMSC),
        cv.Optional(CONF_PORT, default=8080): cv.port,
        cv.Optional(CONF_MAX_UPLOAD_SIZE, default="450MB"):
            cv.validate_bytes,
        cv.Optional(CONF_BUFFER_SIZE, default=8192):
            cv.int_range(min=1024, max=16384),
        cv.Optional(CONF_UPLOAD_TOKEN, default=""):
            cv.string_strict,
        cv.Optional(CONF_OVERWRITE_EXISTING, default=True):
            cv.boolean,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    include_builtin_idf_component("esp_http_server")

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    sd_card = await cg.get_variable(config[CONF_SD_CARD_ID])
    usb_msc = await cg.get_variable(config[CONF_USB_MSC_ID])

    cg.add(var.set_sd_card(sd_card))
    cg.add(var.set_usb_msc(usb_msc))
    cg.add(var.set_port(config[CONF_PORT]))
    cg.add(var.set_max_upload_size(config[CONF_MAX_UPLOAD_SIZE]))
    cg.add(var.set_buffer_size(config[CONF_BUFFER_SIZE]))
    cg.add(var.set_upload_token(config[CONF_UPLOAD_TOKEN]))
    cg.add(var.set_overwrite_existing(config[CONF_OVERWRITE_EXISTING]))

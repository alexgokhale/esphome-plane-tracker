import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.components import esp32, psram
from esphome.components.display import Display
from esphome.components.font import Font
from esphome.const import CONF_ID, CONF_DISPLAY_ID, CONF_LATITUDE, CONF_LONGITUDE
from esphome.const import CONF_TASK_STACK_IN_PSRAM

DEPENDENCIES = ["network", "display", "font", "esp32"]
AUTO_LOAD = ["json"]

plane_tracker_ns = cg.esphome_ns.namespace("plane_tracker")
PlaneTracker = plane_tracker_ns.class_("PlaneTracker", cg.PollingComponent)

CONF_BASE_URL = "base_url"
CONF_FONT_ID = "font_id"
CONF_LARGE_FONT_ID = "large_font_id"
CONF_MAX_ALTITUDE = "max_altitude"
CONF_RADIUS = "radius"
CONF_ZONES = "zones"
CONF_SHOW_DISTANCE = "show_distance"
CONF_SHOW_ROUTE = "show_route"
CONF_SHOW_RUNWAY = "show_runway"
CONF_ON_PLANE_APPEARED = "on_plane_appeared"
CONF_ON_PLANE_GONE = "on_plane_gone"


def validate_http_url(value):
    value = cv.url(value)
    if not value.startswith(("http://", "https://")):
        raise cv.Invalid("URL must start with 'http://' or 'https://'")
    return value.rstrip("/")


CONFIG_SCHEMA = cv.All(
    cv.only_on_esp32,
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(PlaneTracker),
            cv.Optional(CONF_TASK_STACK_IN_PSRAM): psram.validate_task_stack_in_psram,
            cv.GenerateID(CONF_DISPLAY_ID): cv.use_id(Display),
            # Small text: the board's own font, e.g. Pixolletta
            cv.Required(CONF_FONT_ID): cv.use_id(Font),
            # Callsign, altitude and speed: Spleen 8x16 from fonts/spleen/
            cv.Required(CONF_LARGE_FONT_ID): cv.use_id(Font),
            # The transit-tracker-api server, e.g. http://api.example.com:3000
            cv.Optional(CONF_BASE_URL): validate_http_url,
            cv.Optional(CONF_LATITUDE): cv.float_range(min=-90, max=90),
            cv.Optional(CONF_LONGITUDE): cv.float_range(min=-180, max=180),
            # Max altitude in feet - when not set this defaults to the API's value
            cv.Optional(CONF_MAX_ALTITUDE): cv.int_range(min=0, max=100000),
            # Radius in nautical miles - when not set this defaults to the API's value
            cv.Optional(CONF_RADIUS): cv.float_range(min=0.1, max=250),
            # Several altitude and radius pairs.
            cv.Optional(CONF_ZONES): cv.All(
                cv.ensure_list(
                    cv.Schema(
                        {
                            cv.Required(CONF_MAX_ALTITUDE): cv.int_range(
                                min=0, max=100000
                            ),
                            cv.Required(CONF_RADIUS): cv.float_range(
                                min=0.1, max=250
                            ),
                        }
                    )
                ),
                cv.Length(min=1, max=10),
            ),
            cv.Optional(CONF_SHOW_DISTANCE, default=True): cv.boolean,
            cv.Optional(CONF_SHOW_ROUTE, default=True): cv.boolean,
            cv.Optional(CONF_SHOW_RUNWAY, default=True): cv.boolean,
            cv.Optional(CONF_ON_PLANE_APPEARED): automation.validate_automation(
                single=True
            ),
            cv.Optional(CONF_ON_PLANE_GONE): automation.validate_automation(
                single=True
            ),
        }
    ).extend(cv.polling_component_schema("15s")),
    cv.has_at_most_one_key(CONF_ZONES, CONF_MAX_ALTITUDE),
    cv.has_at_most_one_key(CONF_ZONES, CONF_RADIUS),
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    if config.get(CONF_TASK_STACK_IN_PSRAM):
        cg.add(var.set_task_stack_in_psram(True))
        psram.request_external_task_stack()

    cg.add(var.set_display(await cg.get_variable(config[CONF_DISPLAY_ID])))
    cg.add(var.set_font(await cg.get_variable(config[CONF_FONT_ID])))
    cg.add(var.set_large_font(await cg.get_variable(config[CONF_LARGE_FONT_ID])))

    if CONF_BASE_URL in config:
        cg.add(var.set_base_url(config[CONF_BASE_URL]))
    if CONF_LATITUDE in config and CONF_LONGITUDE in config:
        cg.add(var.set_location(config[CONF_LATITUDE], config[CONF_LONGITUDE]))
    if CONF_MAX_ALTITUDE in config:
        cg.add(var.set_max_altitude(config[CONF_MAX_ALTITUDE]))
    if CONF_RADIUS in config:
        cg.add(var.set_radius(config[CONF_RADIUS]))
    for zone in config.get(CONF_ZONES, []):
        cg.add(var.add_zone(zone[CONF_MAX_ALTITUDE], zone[CONF_RADIUS]))

    cg.add(var.set_show_distance(config[CONF_SHOW_DISTANCE]))
    cg.add(var.set_show_route(config[CONF_SHOW_ROUTE]))
    cg.add(var.set_show_runway(config[CONF_SHOW_RUNWAY]))

    if CONF_ON_PLANE_APPEARED in config:
        await automation.build_automation(
            var.get_plane_appeared_trigger(), [], config[CONF_ON_PLANE_APPEARED]
        )
    if CONF_ON_PLANE_GONE in config:
        await automation.build_automation(
            var.get_plane_gone_trigger(), [], config[CONF_ON_PLANE_GONE]
        )

    # Lets the API be reached over https
    esp32.add_idf_sdkconfig_option("CONFIG_MBEDTLS_CERTIFICATE_BUNDLE", True)
    esp32.include_builtin_idf_component("esp_http_client")
    esp32.include_builtin_idf_component("esp-tls")

#include "plane_tracker.h"

#include <cmath>
#include <cstdlib>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"

#include "esphome/components/json/json_util.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::plane_tracker {

static const char *const TAG = "plane_tracker";

static const Color WHITE = Color(0xFFFFFF);
static const Color GREY = Color(0xA7A7A7);
static const Color DEFAULT_CALLSIGN_COLOR = Color(0x5096FF);

// Spleen 8x16 has 2 empty rows above its capitals, so text drawn this far
// up lines up with the top of the board
static const int LARGE_FONT_TOP_PADDING = 2;
// Height of Spleen 8x16's capitals and digits
static const int LARGE_TEXT_HEIGHT = 10;

// The arrow is hidden when the plane is roughly level
static const int MIN_VERTICAL_RATE = 200;

// Keep showing the last plane for up to this duration
static const uint32_t STALE_AFTER_MS = 60 * 1000;

static const size_t MAX_RESPONSE_BYTES = 8 * 1024;

static bool parse_hex_color(const char *str, Color &out) {
  if (str == nullptr || *str == '\0') {
    return false;
  }
  char *end = nullptr;
  unsigned long value = std::strtoul(str, &end, 16);
  if (*end != '\0') {
    return false;
  }
  out = Color(static_cast<uint32_t>(value));
  return true;
}

void PlaneTracker::setup() {
  if (!this->task_.create(&PlaneTracker::fetch_task_, "plane_tracker", 8192, this, 1, this->task_stack_in_psram_)) {
    ESP_LOGE(TAG, "Couldn't start the fetch task");
    this->mark_failed();
    return;
  }
}

void PlaneTracker::update() {
  // Wake the fetch task
  if (this->task_.is_created()) {
    xTaskNotifyGive(this->task_.get_handle());
  }
}

void PlaneTracker::loop() {
  bool has_plane = this->has_plane();
  if (has_plane == this->had_plane_) {
    return;
  }
  this->had_plane_ = has_plane;
  if (has_plane) {
    this->plane_appeared_trigger_.trigger();
  } else {
    this->plane_gone_trigger_.trigger();
  }
}

void PlaneTracker::dump_config() {
  std::lock_guard<std::mutex> lock(this->settings_mutex_);
  ESP_LOGCONFIG(TAG, "Plane Tracker:");
  ESP_LOGCONFIG(TAG, "  Base URL: %s", this->base_url_.c_str());
  if (this->latitude_.has_value() && this->longitude_.has_value()) {
    ESP_LOGCONFIG(TAG, "  Location: %.4f, %.4f", *this->latitude_, *this->longitude_);
  }
  if (this->max_altitude_.has_value()) {
    ESP_LOGCONFIG(TAG, "  Max altitude: %d ft", *this->max_altitude_);
  }
  if (this->radius_.has_value()) {
    ESP_LOGCONFIG(TAG, "  Radius: %.1f nm", *this->radius_);
  }
  for (const auto &zone : this->zones_) {
    ESP_LOGCONFIG(TAG, "  Zone: below %d ft within %.1f nm", zone.first, zone.second);
  }
  LOG_UPDATE_INTERVAL(this);
}

bool PlaneTracker::has_plane() {
  std::lock_guard<std::mutex> lock(this->plane_mutex_);
  if (this->plane_.has_value() && millis() - this->last_success_ms_ > STALE_AFTER_MS) {
    this->plane_.reset();
  }
  return this->plane_.has_value();
}

void PlaneTracker::set_base_url(const std::string &base_url) {
  std::lock_guard<std::mutex> lock(this->settings_mutex_);
  this->base_url_ = base_url;
}

void PlaneTracker::set_location(float latitude, float longitude) {
  std::lock_guard<std::mutex> lock(this->settings_mutex_);
  this->latitude_ = latitude;
  this->longitude_ = longitude;
}

void PlaneTracker::set_max_altitude(int feet) {
  std::lock_guard<std::mutex> lock(this->settings_mutex_);
  this->max_altitude_ = feet;
}

void PlaneTracker::set_radius(float nautical_miles) {
  std::lock_guard<std::mutex> lock(this->settings_mutex_);
  this->radius_ = nautical_miles;
}

void PlaneTracker::add_zone(int max_altitude_feet, float radius_nautical_miles) {
  std::lock_guard<std::mutex> lock(this->settings_mutex_);
  this->zones_.emplace_back(max_altitude_feet, radius_nautical_miles);
}

void PlaneTracker::fetch_task_(void *arg) {
  auto *self = static_cast<PlaneTracker *>(arg);
  while (true) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    self->fetch_();
  }
}

std::string PlaneTracker::build_url_() {
  std::lock_guard<std::mutex> lock(this->settings_mutex_);
  if (this->base_url_.empty() || !this->latitude_.has_value() || !this->longitude_.has_value()) {
    return "";
  }

  std::string url = str_sprintf("%s/planes/closest?lat=%.5f&lon=%.5f", this->base_url_.c_str(),
                                *this->latitude_, *this->longitude_);
  if (this->max_altitude_.has_value()) {
    url += str_sprintf("&maxAltitude=%d", *this->max_altitude_);
  }
  if (this->radius_.has_value()) {
    url += str_sprintf("&radius=%.1f", *this->radius_);
  }
  if (!this->zones_.empty()) {
    url += "&zones=";
    for (size_t i = 0; i < this->zones_.size(); i++) {
      url += str_sprintf("%s%d:%.1f", i == 0 ? "" : ",", this->zones_[i].first, this->zones_[i].second);
    }
  }
  return url;
}

void PlaneTracker::fetch_() {
  std::string url = this->build_url_();
  if (url.empty()) {
    ESP_LOGV(TAG, "Base URL or location not set; skipping");
    return;
  }

  esp_http_client_config_t config = {};
  config.url = url.c_str();
  config.timeout_ms = 5000;
  config.crt_bundle_attach = esp_crt_bundle_attach;

  esp_http_client_handle_t client = esp_http_client_init(&config);
  if (client == nullptr) {
    ESP_LOGW(TAG, "Couldn't create HTTP client");
    return;
  }

  std::string body;
  esp_err_t err = esp_http_client_open(client, 0);
  if (err == ESP_OK) {
    esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);
    if (status == 200) {
      char buffer[512];
      int read;
      while ((read = esp_http_client_read(client, buffer, sizeof(buffer))) > 0) {
        if (body.size() + read > MAX_RESPONSE_BYTES) {
          ESP_LOGW(TAG, "Response too large, skipping");
          body.clear();
          break;
        }
        body.append(buffer, read);
      }
    } else {
      ESP_LOGW(TAG, "API returned HTTP %d", status);
    }
  } else {
    ESP_LOGW(TAG, "Request failed: %s", esp_err_to_name(err));
  }
  esp_http_client_close(client);
  esp_http_client_cleanup(client);

  if (!body.empty()) {
    this->parse_(body);
  }
}

void PlaneTracker::parse_(const std::string &body) {
  std::optional<Plane> parsed;

  bool valid = json::parse_json(body, [&parsed](JsonObject root) -> bool {
    if (!root["plane"].is<JsonObject>()) {
      // The API sends "plane": null when nothing is in range
      return root["plane"].isNull();
    }
    JsonObject p = root["plane"];

    Plane plane;
    const char *callsign = p["callsign"] | (const char *) nullptr;
    const char *registration = p["registration"] | (const char *) nullptr;
    plane.callsign = callsign ? callsign : registration ? registration : str_upper_case(p["hex"] | "");

    if (!parse_hex_color(p["callsignColor"] | "", plane.callsign_color)) {
      plane.callsign_color = DEFAULT_CALLSIGN_COLOR;
    }
    if (!parse_hex_color(p["altitudeColor"] | "", plane.altitude_color)) {
      plane.altitude_color = WHITE;
    }

    plane.type = p["type"] | "";
    plane.altitude = p["altitude"] | 0;
    if (p["verticalRate"].is<int>()) {
      plane.vertical_rate = p["verticalRate"].as<int>();
    }
    if (p["groundSpeed"].is<int>()) {
      plane.ground_speed = p["groundSpeed"].as<int>();
    }
    plane.distance = str_sprintf("%gnm %s", p["distance"] | 0.0f, p["compass"] | "");

    const char *origin = p["origin"]["iata"] | (const char *) nullptr;
    const char *destination = p["destination"]["iata"] | (const char *) nullptr;
    if (origin && destination) {
      plane.route = str_sprintf("%s-%s", origin, destination);
    }
    plane.runway = p["runway"]["runway"] | "";

    parsed = plane;
    return true;
  });

  if (!valid) {
    ESP_LOGW(TAG, "Couldn't parse the API response");
    return;
  }

  std::lock_guard<std::mutex> lock(this->plane_mutex_);
  this->plane_ = parsed;
  this->last_success_ms_ = millis();
}

void PlaneTracker::draw_arrow_(int x, int y, bool down, Color color) {
  // 5x7: a 3-row triangle and a 4-pixel shaft
  if (down) {
    for (int i = 0; i <= 3; i++) this->display_->draw_pixel_at(x + 2, y + i, color);
    for (int i = 0; i < 3; i++)
      for (int dx = i; dx <= 4 - i; dx++) this->display_->draw_pixel_at(x + dx, y + 4 + i, color);
  } else {
    for (int i = 0; i < 3; i++)
      for (int dx = 2 - i; dx <= 2 + i; dx++) this->display_->draw_pixel_at(x + dx, y + i, color);
    for (int i = 3; i <= 6; i++) this->display_->draw_pixel_at(x + 2, y + i, color);
  }
}

void PlaneTracker::draw() {
  std::optional<Plane> current;
  {
    std::lock_guard<std::mutex> lock(this->plane_mutex_);
    current = this->plane_;
  }
  if (!current.has_value()) {
    return;
  }
  const Plane &plane = *current;

  auto *d = this->display_;
  int width = d->get_width();
  int large_y = -LARGE_FONT_TOP_PADDING;
  int _, text_width;

  // Left: large callsign, type and distance, then route and runway
  d->print(0, large_y, this->large_font_, plane.callsign_color, display::TextAlign::TOP_LEFT,
           plane.callsign.c_str());

  int x = 0;
  if (!plane.type.empty()) {
    d->print(0, 14, this->font_, WHITE, display::TextAlign::TOP_LEFT, plane.type.c_str());
    this->font_->measure(plane.type.c_str(), &text_width, &_, &_, &_);
    x = text_width + 5;
  }
  if (this->show_distance_) {
    d->print(x, 14, this->font_, GREY, display::TextAlign::TOP_LEFT, plane.distance.c_str());
  }

  x = 0;
  if (this->show_route_ && !plane.route.empty()) {
    d->print(0, 24, this->font_, GREY, display::TextAlign::TOP_LEFT, plane.route.c_str());
    this->font_->measure(plane.route.c_str(), &text_width, &_, &_, &_);
    x = text_width + 4;
  }
  if (this->show_runway_ && !plane.runway.empty()) {
    d->print(x, 24, this->font_, WHITE, display::TextAlign::TOP_LEFT, plane.runway.c_str());
  }

  // Right: altitude and speed, with small units
  int unit_x = width - 15;
  std::string altitude = to_string(plane.altitude);
  d->print(unit_x - 2, large_y, this->large_font_, plane.altitude_color, display::TextAlign::TOP_RIGHT,
           altitude.c_str());
  d->print(unit_x, LARGE_TEXT_HEIGHT - 8, this->font_, plane.altitude_color, display::TextAlign::TOP_LEFT, "ft");
  if (plane.vertical_rate.has_value() && std::abs(*plane.vertical_rate) >= MIN_VERTICAL_RATE) {
    this->draw_arrow_(unit_x + 10, LARGE_TEXT_HEIGHT - 7, *plane.vertical_rate < 0, plane.altitude_color);
  }

  if (plane.ground_speed.has_value()) {
    int speed_y = LARGE_TEXT_HEIGHT + 4;
    std::string speed = to_string(*plane.ground_speed);
    d->print(unit_x - 2, speed_y - LARGE_FONT_TOP_PADDING, this->large_font_, WHITE, display::TextAlign::TOP_RIGHT,
             speed.c_str());
    d->print(unit_x, speed_y + LARGE_TEXT_HEIGHT - 8, this->font_, WHITE, display::TextAlign::TOP_LEFT, "kt");
  }
}

}  // namespace esphome::plane_tracker

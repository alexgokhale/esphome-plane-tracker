#pragma once

#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/static_task.h"
#include "esphome/components/display/display.h"
#include "esphome/components/font/font.h"

namespace esphome::plane_tracker {

struct Plane {
  // Callsign, or the registration/ICAO address when there isn't one
  std::string callsign;
  Color callsign_color;
  std::string type;
  int altitude;
  Color altitude_color;
  std::optional<int> vertical_rate;
  std::optional<int> ground_speed;
  // e.g. "2.0nm E"
  std::string distance;
  // e.g. "CAI-LHR", empty when the route isn't known
  std::string route;
  // e.g. "27R", empty unless the plane is landing or taking off
  std::string runway;
};

class PlaneTracker : public PollingComponent {
 public:
  void setup() override;
  void update() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  // Draw the closest plane
  void draw();
  bool has_plane();

  void set_display(display::Display *display) { this->display_ = display; }
  void set_font(font::Font *font) { this->font_ = font; }
  void set_large_font(font::Font *font) { this->large_font_ = font; }

  void set_base_url(const std::string &base_url);
  void set_location(float latitude, float longitude);
  void set_max_altitude(int feet);
  void set_radius(float nautical_miles);
  void add_zone(int max_altitude_feet, float radius_nautical_miles);

  void set_show_distance(bool show) { this->show_distance_ = show; }
  void set_show_route(bool show) { this->show_route_ = show; }
  void set_show_runway(bool show) { this->show_runway_ = show; }

  Trigger<> *get_plane_appeared_trigger() { return &this->plane_appeared_trigger_; }
  Trigger<> *get_plane_gone_trigger() { return &this->plane_gone_trigger_; }

  void set_task_stack_in_psram(bool psram) { this->task_stack_in_psram_ = psram; }

 protected:
  static void fetch_task_(void *arg);
  void fetch_();
  std::string build_url_();
  void parse_(const std::string &body);
  void draw_arrow_(int x, int y, bool down, Color color);

  display::Display *display_{nullptr};
  font::Font *font_{nullptr};
  font::Font *large_font_{nullptr};

  std::mutex settings_mutex_;
  std::string base_url_;
  std::optional<float> latitude_;
  std::optional<float> longitude_;
  std::optional<int> max_altitude_;
  std::optional<float> radius_;
  std::vector<std::pair<int, float>> zones_;

  bool show_distance_{true};
  bool show_route_{true};
  bool show_runway_{true};

  std::mutex plane_mutex_;
  std::optional<Plane> plane_;
  uint32_t last_success_ms_{0};

  bool had_plane_{false};

  StaticTask task_;
  bool task_stack_in_psram_{false};

  Trigger<> plane_appeared_trigger_;
  Trigger<> plane_gone_trigger_;
};

}  // namespace esphome::plane_tracker

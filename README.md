# esphome-plane-tracker

An ESPHome component that shows the closest plane on
a [Transit Tracker](https://github.com/EastsideUrbanism/transit-tracker) board.

Requires a modified version of the [transit-tracker-api](https://github.com/alexgokhale/transit-tracker-api) that
supports plane tracking.

![](docs/example.png)

## Usage

```yaml
external_components:
  - source: github://alexgokhale/esphome-plane-tracker
    components:
      - plane_tracker

font:
  - file: https://raw.githubusercontent.com/alexgokhale/esphome-plane-tracker/main/fonts/spleen/spleen-8x16.bdf
    id: spleen

display:
  - platform: hub75
    # ...
    pages:
      - id: plane_page
        lambda: |-
          id(planes).draw();

plane_tracker:
  id: planes
  font_id: pixolletta
  large_font_id: spleen
  base_url: http://api.example.com:3000
  latitude: 51.5072
  longitude: -0.1276
  on_plane_appeared:
    - display.page.show: plane_page
```

| Setting                                      | Default |                                                                                         |
|----------------------------------------------|---------|-----------------------------------------------------------------------------------------|
| `base_url`                                   | -       | The transit-tracker-api server                                                          |
| `latitude`, `longitude`                      | -       | Where to look for planes                                                                |
| `font_id`                                    | -       | Font for the small text                                                                 |
| `large_font_id`                              | -       | Font for the callsign, altitude and speed                                               |
| `max_altitude`                               | 15000ft | Ignore planes above this, in feet                                                       |
| `radius`                                     | 10nm    | How far out to look for planes                                                          |
| `zones`                                      | -       | Several `max_altitude` and `radius` pairs                                               |
| `show_distance`, `show_route`, `show_runway` | `true`  | Which details to show                                                                   |
| `update_interval`                            | `15s`   | How often to fetch new data. Much faster and adsb.lol may rate-limit the API            |
| `on_plane_appeared`, `on_plane_gone`         | -       | Actions to run when a plane comes into range or leaves it, e.g. switching display pages |

The location, altitude and radius can also be changed while running with `set_location()`, `set_max_altitude()` and
`set_radius()`.

If the API can't be reached, the last plane stays on screen for up to a minute.

## Fonts

The small text uses the board's own font. The large text uses **Spleen 8×16**.

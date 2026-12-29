# Sensirion SEN6x Zigbee Router

ESP32-C6 + ESP-IDF 6.0 + esp-zigbee-sdk 

[Printable case](https://github.com/h0lad/3D-Printable-case-for-Sensirion-Sensors)

## Wiring

| SEN6x | [Sensirion wire color](https://developer.sensirion.com/product-support/sen6x-environmental-sensor-node) | ESP32-C6 |
| --- | --- | --- |
| 1 · VDD | Red | 3.3 V |
| 2 · GND | Black | GND |
| 3 · SDA | Green | D10 / GPIO18 |
| 4 · SCL | Yellow | D9 / GPIO20 |
| 5 · GND | Blue | Optional, internally tied to pin 2 |
| 6 · VDD | Violet | Optional, internally tied to pin 1 |


Important:

- Allow 350 mA for sensor peaks plus the ESP32 load. 
- Pull SDA and SCL up to 3.3 V.
- Normally open button between D7/GPIO17 and D8/GPIO19. Press to pair or retry. 

Hold 5 s for factory reset.

## Build and flash

```sh
git submodule update --init --recursive
idf.py set-target esp32c6
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

## Zigbee2MQTT

1. Copy [sen6x.mjs](zigbee2mqtt/sen6x.mjs) to `external_converters/`.
2. For Zigbee2MQTT 2.11+ -> set `advanced.enable_external_js` to `true` in `configuration.yaml`.
3. Restart Zigbee2MQTT -> Permit Join -> power on the board.

The same converter supports every listed SEN6x model. The universal device uses the detected sensor model to show only supported measurements; unsupported channels are also skipped during configuration. If the hardware model is not yet known, all measurement fields remain available for discovery.


### Particle counts

Non-overlapping bands in particles/cm³.

| Diameter (µm) | Property | Endpoint |
| --- | --- | --- |
| 0.3–0.5 | `particles_03_05` | 8 |
| 0.5–1 | `particles_05_1` | 9 |
| 1–2.5 | `particles_1_25` | 10 |
| 2.5–4 | `particles_25_4` | 11 |
| 4–10 | `particles_4_10` | 12 |

### Settings and diagnostics

After updating the firmware and converter, restart Zigbee2MQTT and reconfigure the device. Existing heartbeat settings are preserved: set `report_max_interval` to `1800` if the device previously used 3600 seconds.

| `reporting_status` | When measurements are sent |
| --- | --- |
| `CYCLIC` | Every `report_interval` seconds, even if values stay the same |
| `ADAPTIVE_LEARNING` | Cyclic reports for 24 hours of fresh measurements, without event detection |
| `ADAPTIVE` | Relative changes trigger early reports; quiet channels report every 30 minutes by default |

Enabling adaptive reporting, replacing the sensor or restarting the board starts a new 24-hour learning period. Thresholds then follow the current level and local variability, so moving the sensor does not require another learning day. The robust daily profile tolerates occasional cooking, showering and vacuuming periods. See [algorithm, research and tests](docs/reporting.md).

| Property | Meaning |
| --- | --- |
| `adaptive_reporting` | Enable adaptive reporting (default on) or switch to cyclic reporting |
| `report_learning_period` | Read-only diagnostic: fixed 1440 min (24 h) |
| `report_interval` | Cyclic and learning interval, 5–3600 s (default 30); does not delay adaptive events |
| `report_max_interval` | Adaptive heartbeat, 300–3600 s (default 1800); earlier event reports restart the timer |
| `auto_clean_interval` | 1–254 days of continuous measurement, 0 disables |
| `manual_clean` | Send `START` while ready. Measurements pause for 10 s. |
| `sensor_serial`, `sensor_firmware` | Module identity |
| `sensor_status`, `particle_status` | Sensor state and particle data quality |
| `fan_speed_warning`, `sensor_errors` | Current fan warning and latched faults |

## USB console

```sh
python3 -m pip install pyserial==3.5
python3 tools/sen6x_cli.py ports
python3 tools/sen6x_cli.py check
python3 tools/sen6x_cli.py -p /dev/ttyACM0 shell
python3 tools/sen6x_cli.py --count 30 --interval 2 watch read > samples.jsonl
```

| Task | Shell commands |
| --- | --- |
| Inspect | `help`, `ping`, `info`, `read`, `mass`, `router`, `settings`, `reporting` |
| Configure | `set adaptive_reporting 1`, `set report_max_interval 1800`, `set auto_clean_interval 7` |
| Control | `clean`, `publish`, `pair` |

Use `watch router` over USB for network diagnostics and OTA progress. During a download, `ota_received` counts bytes of the complete Zigbee image, including its header. Compare it with `ota_total`.

## Zigbee OTA

**Prefer USB. A failed OTA update can leave the node unreachable.**

Add to Zigbee2MQTT’s `configuration.yaml`, then restart -> OTA -> Check -> Update

```yaml
ota:
  zigbee_ota_override_index_location: https://github.com/h0lad/zigbee_sensirion_sen6x_router_sensor/releases/latest/download/index.json
```


## License
[AGPLv3](LICENSE) with [Espressif SDK linking exception](LICENSE-EXCEPTION)

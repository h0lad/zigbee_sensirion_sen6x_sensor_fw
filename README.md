# ESP32C6-based Zigbee Router/Sensor for Sensirion SEN6x sensors

Based on ESP-IDF v6.0 + esp-zigbee-sdk

# 3D Printable Case

[https://github.com/h0lad/3D-Printable-case-for-Sensirion-Sensors](https://github.com/h0lad/3D-Printable-case-for-Sensirion-Sensors)


## Wiring

| Connection | Board |
| --- | --- |
| SEN6x SDA, pin 3 | D10 / GPIO18 |
| SEN6x SCL, pin 4 | D9 / GPIO20 |
| SEN6x VDD, pin 1 | 3.3 V |
| SEN6x GND, pin 2 | GND |
| Normally open button | Between D7/GPIO17 and D8/GPIO19 |

Allow 350 mA sensor peaks plus ESP32 load. Fit SDA/SCL pull-ups to 3.3 V.

## Build and flash

With ESP-IDF activated:

```sh
git submodule update --init --recursive
idf.py set-target esp32c6
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

Prebuilt firmware: **Actions -> Firmware -> sen6x-zigbee-esp32c6**.

| Image | Flash offset | Pairing |
| --- | --- | --- |
| `*.factory.bin` | `0x0` | Cleared |
| `*.app.bin` | `0x20000` | Preserved |

## Zigbee2MQTT

1. Copy [sen6x.mjs](zigbee2mqtt/sen6x.mjs) to Zigbee2MQTT's `external_converters/`.
2. For Zigbee2MQTT >=2.11, merge into `configuration.yaml`:

   ```yaml
   advanced:
     enable_external_js: true
   ```

3. Restart Zigbee2MQTT, enable **Permit join**, and power the board. Device: `SEN6x-Router`.

## Controls

- Short press: retry pairing/recovery.
- Hold 5 seconds: factory reset.
- Sensor changes need no re-pairing.

## License

[AGPLv3](LICENSE) with an [Espressif SDK linking exception](LICENSE-EXCEPTION).

# BLE node firmware (ESP-IDF, NimBLE observer)

A passive BLE scanner that **knows nobody**. It listens to advertisements, keeps only
resolvable private addresses (the rotating addresses of phones and watches), aggregates
the max RSSI per address over `BLE_FLUSH_MS`, and publishes the batch on
`lifeos/ble/<node>/adv` over MQTT/mTLS. IRK resolution happens on a trusted host
(`ble_irk/` in this repository) — never on the node: an ESP32 on a shelf can be dumped
over USB in 30 seconds, and an IRK is a tracking key.

Field-hardened (v0.2): after a node stayed 37 h associated to Wi-Fi with a dead MQTT
session, it now restarts itself if MQTT has been down for `BLE_REBOOT_MQTT_DOWN_S`
(doubling back-off, capped at 1 h), if the broker has acknowledged no QoS 1 status for
`BLE_REBOOT_NO_ACK_S` (half-open session), if no advertisement was received for
`BLE_REBOOT_SCAN_STALL_S` (frozen NimBLE host), or if the publish task stalls (task
watchdog). The restart reason survives the reboot in RTC memory and is reported in the
next status message.

This firmware is deployed in the home lab (ESP32 / ESP32-S3 boards). It is **not
compiled as part of this repository** (no ESP-IDF in CI). Comments are in French.

```sh
idf.py set-target esp32s3            # or esp32
idf.py menuconfig                    # Example Connection Configuration: Wi-Fi SSID/password
                                     # MLN BLE node: node name, broker URI, timers
# certificates: main/certs/README.md (CN = ble-<node>)
idf.py build flash monitor
```

`sdkconfig.defaults` contains placeholders only (`A_RENSEIGNER` = "to fill in").

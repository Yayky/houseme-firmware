// Copy this file to secrets.h and fill it in. secrets.h is in .gitignore: never commit it (DESIGN.md D16).
#pragma once

#define WIFI_SSID   "laptop-hotspot-name"     // the hotspot must be 2.4 GHz: the ESP32 cannot see 5 GHz
#define WIFI_PASS   "hotspot-password"

#define MQTT_HOST   "broker.example"          // Joensley's broker: name or IP
#define MQTT_PORT   1883                      // 8883 once TLS is on
#define MQTT_USER   ""                        // empty = no login
#define MQTT_PASS   ""

// One login per board for usb_relay.py (--node entrance / common). It uses these first,
// then MQTT_USER/MQTT_PASS above, then asks.
#define MQTT_USER_ENTRANCE  "houseme-entrance"
#define MQTT_PASS_ENTRANCE  ""
#define MQTT_USER_COMMON    "houseme-common"
#define MQTT_PASS_COMMON    ""

#define MQTT_TLS    0                         // 1 = encrypted; then paste the broker's CA certificate below
#define MQTT_CA_CERT ""
/* For TLS, replace the empty MQTT_CA_CERT above with the broker's CA certificate, e.g.
#define MQTT_CA_CERT "-----BEGIN CERTIFICATE-----\n" \
                     "....\n" \
                     "-----END CERTIFICATE-----\n"
*/

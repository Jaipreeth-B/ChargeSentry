// ChargeSentry ESP32 Bay 1 node - site configuration. Edit before upload.
#pragma once

#define WIFI_SSID      "YOUR_WIFI_SSID"
#define WIFI_PASSWORD  "YOUR_WIFI_PASSWORD"

// IP address of the Raspberry Pi running QNX (see `ifconfig` on the Pi).
// Give the Pi a DHCP reservation on your router so this does not change.
#define QNX_HOST_IP    "192.168.1.50"
#define QNX_UDP_PORT   5005

#define BAY_ID         1
#define DHT_PIN        4      // GPIO4 (D4 on most NodeMCU-32S boards)
#define SAMPLE_PERIOD_MS 2000 // DHT11 must not be read faster than ~1 Hz

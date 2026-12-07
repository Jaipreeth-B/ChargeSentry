// ChargeSentry - Bay 1 physical sensor node (ESP32 NodeMCU + DHT11).
//
// Reads air temperature from a DHT11 every SAMPLE_PERIOD_MS and sends a UDP
// datagram to the QNX bay monitor (cs_bay1_net) on the Raspberry Pi:
//
//     CS1,<bay>,<session>,<seq>,<temp_c_x10>,<valid>*<CRC>\n
//
//   session : random 32-bit hex chosen at boot -> QNX detects node reboots
//   seq     : increments on EVERY sample, valid or not -> QNX drops duplicates
//   temp    : tenths of a degree C (e.g. 254 = 25.4 C), signed
//   valid   : 1 good reading, 0 sensor read failed / out of DHT11 range
//   CRC     : CRC-8 poly 0x07 over the text before '*' (same as UnoWatchdogCore.h)
//
// Libraries (Arduino Library Manager): "DHT sensor library" by Adafruit
// (+ "Adafruit Unified Sensor"). Board: ESP32 Dev Module / NodeMCU-32S.
//
// Wiring (DHT11 3-pin module with on-board pull-up):
//   DHT11 VCC -> ESP32 3V3   (3.3 V keeps DATA at a level the ESP32 tolerates)
//   DHT11 GND -> ESP32 GND
//   DHT11 DATA-> ESP32 GPIO4
// Bare 4-pin DHT11: add a 10 kOhm pull-up from DATA to 3V3 (NOT to 5 V).

#include <WiFi.h>
#include <WiFiUdp.h>
#include <DHT.h>
#include "config.h"

static DHT dht(DHT_PIN, DHT11);
static WiFiUDP udp;
static uint32_t sessionId = 0;
static uint32_t seq = 0;
static uint32_t lastSampleMs = 0;

// Must stay identical to cs::crc8 in firmware/uno_watchdog/UnoWatchdogCore.h
static uint8_t crc8(const char* data, size_t len) {
    uint8_t crc = 0;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint8_t>(data[i]);
        for (uint8_t b = 0; b < 8; ++b) {
            crc = (crc & 0x80) ? static_cast<uint8_t>((crc << 1) ^ 0x07)
                               : static_cast<uint8_t>(crc << 1);
        }
    }
    return crc;
}

static void ensureWifi() {
    if (WiFi.status() == WL_CONNECTED) return;
    Serial.printf("WiFi: connecting to %s\n", WIFI_SSID);
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 10000) {
        delay(250);
    }
    if (WiFi.status() == WL_CONNECTED) {
        Serial.printf("WiFi: connected, IP %s\n", WiFi.localIP().toString().c_str());
    } else {
        Serial.println("WiFi: not connected (QNX will time Bay 1 out as stale)");
    }
}

void setup() {
    Serial.begin(115200);
    delay(200);
    dht.begin();
    sessionId = esp_random();
    Serial.printf("ChargeSentry Bay %d node, session %08lX\n", BAY_ID,
                  static_cast<unsigned long>(sessionId));
    ensureWifi();
}

void loop() {
    uint32_t now = millis();
    if (now - lastSampleMs < SAMPLE_PERIOD_MS) {
        delay(10);
        return;
    }
    lastSampleMs = now;
    ensureWifi();

    float t = dht.readTemperature();  // Celsius
    // DHT11 specified range is 0..50 C; anything else is treated as invalid.
    bool valid = !isnan(t) && t >= 0.0f && t <= 50.0f;
    long tx10 = valid ? lroundf(t * 10.0f) : 0;

    char body[64];
    int n = snprintf(body, sizeof(body), "CS1,%d,%08lX,%lu,%ld,%d", BAY_ID,
                     static_cast<unsigned long>(sessionId),
                     static_cast<unsigned long>(seq), tx10, valid ? 1 : 0);
    if (n <= 0 || n >= static_cast<int>(sizeof(body))) return;
    char frame[72];
    snprintf(frame, sizeof(frame), "%s*%02X\n", body, crc8(body, static_cast<size_t>(n)));
    ++seq;

    if (WiFi.status() == WL_CONNECTED) {
        udp.beginPacket(QNX_HOST_IP, QNX_UDP_PORT);
        udp.write(reinterpret_cast<const uint8_t*>(frame), strlen(frame));
        udp.endPacket();
    }
    Serial.print(frame);
}

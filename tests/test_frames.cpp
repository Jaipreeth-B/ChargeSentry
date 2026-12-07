#include <cstring>

#include "chargesentry/sensor_frame.hpp"
#include "check.hpp"

using namespace cs;

TEST(sensor_roundtrip) {
    SensorFrame f;
    f.bay = 1;
    f.session = 0xDEADBEEF;
    f.seq = 42;
    f.temp_c_x10 = -35;
    f.valid = true;
    char buf[96];
    std::size_t n = formatSensorFrame(buf, sizeof(buf), f);
    CHECK(n > 0);
    SensorFrame g;
    CHECK(parseSensorFrame(buf, n, &g));
    CHECK(g.bay == 1 && g.session == 0xDEADBEEF && g.seq == 42 && g.temp_c_x10 == -35 && g.valid);
}

TEST(sensor_rejects_garbage) {
    SensorFrame g;
    const char* bad[] = {"", "hello", "CS1,1,0,1,250,1", "CS1,1,0,1,250,1*00", "CS1,1,ZZ,1,250,1*00"};
    for (const char* b : bad) CHECK(!parseSensorFrame(b, std::strlen(b), &g));
    char buf[96];
    std::strcpy(buf, "CS1,1,0000ABCD,5,250,2");  // valid flag must be 0/1
    std::size_t n = sealFrame(buf, std::strlen(buf), sizeof(buf));
    CHECK(!parseSensorFrame(buf, n, &g));
    std::strcpy(buf, "CS1,1,0000ABCD,5,250,1,9");  // extra field
    n = sealFrame(buf, std::strlen(buf), sizeof(buf));
    CHECK(!parseSensorFrame(buf, n, &g));
}

TEST(esp32_crc_matches_known_value) {
    // The ESP32 sketch copies crc8(); pin its output for one string so a
    // divergence between the copies is caught.
    const char* s = "CS1,1,00000001,0,254,1";
    CHECK(crc8(s, std::strlen(s)) == 0xD4);  // also printed by the ESP32 serial monitor as "*D4"
    CHECK(crc8("123456789", 9) == 0xF4);  // CRC-8 (poly 0x07) check value
}

int main() {
    RUN(sensor_roundtrip);
    RUN(sensor_rejects_garbage);
    RUN(esp32_crc_matches_known_value);
    return finish();
}

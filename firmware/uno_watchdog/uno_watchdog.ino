// ChargeSentry - Arduino Uno independent cutoff ("heartbeat watchdog").
//
// The Uno alone drives the relay inputs. QNX (Raspberry Pi 4B) sends a
// command frame every ~200 ms over USB serial with a CHANGING heartbeat and
// the permitted state of both bays. If fresh commands stop for
// HEARTBEAT_TIMEOUT_MS, the Uno releases both relays on its own.
//
// Protocol and state machine: UnoWatchdogCore.h (shared with the QNX build).
//
// Wiring (see docs/HARDWARE_WIRING.md):
//   D7  -> relay module IN1 (Bay 1)
//   D8  -> relay module IN2 (Bay 2)
//   5V  -> relay module VCC, GND -> relay module GND
//   USB -> Raspberry Pi USB port (appears as /dev/serusb1 on QNX)
//
// Arduino IDE: Board "Arduino Uno". Upload with the relay load supply OFF.

#include <avr/wdt.h>
#include "UnoWatchdogCore.h"

// ---------------- configuration ----------------
static const uint8_t PIN_RELAY1 = 7;
static const uint8_t PIN_RELAY2 = 8;
// Most blue 2-channel opto relay boards energise when IN is LOW.
// Check YOUR module: with this sketch running and no QNX, both relay LEDs
// must be OFF. If they are ON, flip this constant.
static const bool RELAY_ACTIVE_LOW = true;
// Heartbeat loss timeout. QNX sends every 200 ms by default, so 1000 ms
// tolerates 4 lost frames. Record the value you use in your test log.
static const uint32_t HEARTBEAT_TIMEOUT_MS = 1000;
static const uint32_t STATUS_PERIOD_MS = 1000;
static const unsigned long BAUD = 115200;
// ------------------------------------------------

static cs::WatchdogCore core(HEARTBEAT_TIMEOUT_MS);
static char lineBuf[48];
static uint8_t lineLen = 0;
static bool lineOverflow = false;
static uint32_t lastStatusMs = 0;
static bool appliedR1 = true, appliedR2 = true;  // force first write

static void driveRelay(uint8_t pin, bool on) {
    bool level = on ? !RELAY_ACTIVE_LOW : RELAY_ACTIVE_LOW;
    digitalWrite(pin, level ? HIGH : LOW);
}

static void applyOutputs() {
    if (core.relay1() != appliedR1) {
        appliedR1 = core.relay1();
        driveRelay(PIN_RELAY1, appliedR1);
    }
    if (core.relay2() != appliedR2) {
        appliedR2 = core.relay2();
        driveRelay(PIN_RELAY2, appliedR2);
    }
}

static void sendAck(uint16_t hb) {
    char out[32];
    size_t n = cs::formatAck(out, sizeof(out), hb, core.relay1(), core.relay2(), core.mode());
    if (n) Serial.write(reinterpret_cast<const uint8_t*>(out), n);
}

static void sendStatus() {
    char out[40];
    size_t n = cs::formatStatus(out, sizeof(out), core);
    if (n) Serial.write(reinterpret_cast<const uint8_t*>(out), n);
}

static void handleLine(const char* line, size_t len) {
    cs::Command cmd;
    if (!cs::parseCommand(line, len, &cmd)) {
        core.onRejectedFrame();
        return;
    }
    cs::CommandResult r = core.onCommand(cmd, millis());
    applyOutputs();  // apply BEFORE acknowledging
    if (r != cs::CMD_DUPLICATE) sendAck(cmd.hb);
}

void setup() {
    MCUSR = 0;
    wdt_disable();
    // Set the OFF level while the pins are still inputs (this enables the
    // pull-up for active-low boards) so there is no ON glitch at power-up.
    driveRelay(PIN_RELAY1, false);
    driveRelay(PIN_RELAY2, false);
    pinMode(PIN_RELAY1, OUTPUT);
    pinMode(PIN_RELAY2, OUTPUT);
    driveRelay(PIN_RELAY1, false);
    driveRelay(PIN_RELAY2, false);
    appliedR1 = appliedR2 = false;
    pinMode(LED_BUILTIN, OUTPUT);
    Serial.begin(BAUD);
    // AVR hardware watchdog: if this sketch itself hangs, the MCU resets and
    // the relay pins return to inputs (OFF on typical active-low boards).
    wdt_enable(WDTO_500MS);
    sendStatus();
}

void loop() {
    wdt_reset();
    while (Serial.available() > 0) {
        char c = static_cast<char>(Serial.read());
        if (c == '\n') {
            if (!lineOverflow && lineLen > 0) {
                lineBuf[lineLen] = '\0';
                handleLine(lineBuf, lineLen);
            } else if (lineOverflow) {
                core.onRejectedFrame();
            }
            lineLen = 0;
            lineOverflow = false;
        } else if (c != '\r') {
            if (lineLen < sizeof(lineBuf) - 1) {
                lineBuf[lineLen++] = c;
            } else {
                lineOverflow = true;
            }
        }
    }

    uint32_t now = millis();
    if (core.tick(now)) {
        applyOutputs();
        sendStatus();  // announce the trip immediately
    }
    applyOutputs();

    if (now - lastStatusMs >= STATUS_PERIOD_MS) {
        lastStatusMs = now;
        sendStatus();
    }

    // On-board LED: solid = running, fast blink = tripped, slow blink = boot.
    if (core.mode() == cs::MODE_RUNNING) {
        digitalWrite(LED_BUILTIN, HIGH);
    } else if (core.mode() == cs::MODE_TRIPPED) {
        digitalWrite(LED_BUILTIN, (now / 100) % 2 ? HIGH : LOW);
    } else {
        digitalWrite(LED_BUILTIN, (now / 500) % 2 ? HIGH : LOW);
    }
}

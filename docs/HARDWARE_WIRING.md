# ChargeSentry hardware connections

Two low-voltage LED "bays" stand in for e-scooter chargers. QNX on the
Raspberry Pi decides which bay may be on. The Arduino Uno alone drives the
relays and drops both if QNX stops sending fresh heartbeats.

```
            Wi-Fi (UDP 5005)                 Ethernet
 [ESP32 + DHT11] ~~~~~~~~~~~~~> [ Router ] ===========> [Raspberry Pi 4B, QNX 8.0]
   Bay 1 sensor                                          cs_isolator, cs_bay1_net,
                                                         cs_bay2_sim (Bay 2 simulated)
                                                                 |
                                                                 | USB A-B cable
                                                                 | (/dev/serusb1, 115200 8N1)
                                                                 v
                                                         [Arduino Uno]  watchdog
                                                           D7 ---> IN1 \
                                                           D8 ---> IN2  > 2-ch relay module
                                                           5V ---> VCC /
                                                           GND --> GND
                                                                 |
                                         relay contacts (isolated from the logic side)
                                                                 v
                              5 V 10 A supply -> COM -> NO -> 330 R -> LED -> 0 V   (x2)
```

## Bill of materials (from the build guide)

| Part | Qty | Note |
|---|---|---|
| Raspberry Pi 4B (4 GB), 32 GB microSD, Pi 4 USB-C supply | 1 | Runs QNX |
| ESP32 NodeMCU + DHT11 | 1 each | Bay 1 sensor |
| Arduino Uno + USB A-B **data** cable | 1 | Watchdog + relay driver |
| 2-channel relay module (or 2 × 1-channel) | 1 | Check polarity and supply |
| Red LED + 330 Ω ¼ W resistor | 2 pairs | One resistor per LED |
| 5 V DC supply (10 A rated) | 1 | Indicator power only |
| Router + Ethernet cable, jumpers, insulated terminals / heat-shrink | — | No breadboard needed |
| **Recommended extra:** inline fuse holder + 1 A fuse | 1 | See "Safety" |

## 1. Bay 1 sensor: ESP32 + DHT11

| DHT11 pin | ESP32 pin | Note |
|---|---|---|
| VCC (+) | **3V3** | DHT11 runs at 3.3–5.5 V. At 3.3 V the DATA line stays at a level the ESP32 GPIO tolerates (ESP32 pins are **not** 5 V tolerant). |
| DATA (out) | **GPIO4** | Change `DHT_PIN` in `config.h` if you use another pin |
| GND (−) | GND | |

* **3-pin DHT11 module** (small PCB): it already has the pull-up resistor.
* **Bare 4-pin DHT11:** add a **10 kΩ pull-up from DATA to 3V3**, not to 5 V.
  Pin 3 is not connected.
* Power the ESP32 from a USB cable (a laptop or a USB charger).
* Edit `firmware/esp32_bay1/config.h`: Wi-Fi SSID/password and the Pi's IP.
  Upload with the Arduino IDE ("ESP32 Dev Module"). Install the libraries
  "DHT sensor library" (Adafruit) and "Adafruit Unified Sensor".
* Serial monitor at 115200 should print frames like
  `CS1,1,8F3A21C0,17,254,1*XX` (XX = CRC) every 2 s.

## 2. Raspberry Pi ↔ Arduino Uno

* Plug the Uno into a Pi USB port with a **data** USB A-B cable. This also
  powers the Uno.
* On QNX it appears as `/dev/serusb1` (CDC-ACM, driver `devc-serusb`).
* No flow control is used. QNX SDP 8.0 known issues 2967436 / 2968229 report
  serial errors with software flow control.
* Opening the port resets the Uno (DTR). `start_pi.sh` waits 2 s, and the
  Uno boots with both relays OFF.
* **Test this link before wiring the relays** (build guide): start
  `cs_isolator --serial /dev/serusb1` and run `cs_ctl status`. It should show
  `uno: mode=R link=OK`.

## 3. Uno ↔ relay module (control side)

| Uno | Relay module | Note |
|---|---|---|
| D7 | IN1 | Bay 1 |
| D8 | IN2 | Bay 2 |
| 5V | VCC | A 2-channel module draws about 140 mA with both coils on. USB can supply that. |
| GND | GND | |

* Many modules have a **JD-VCC / VCC jumper**. Leave it fitted when the relay
  coils run from the Uno's 5 V.
* **Polarity:** most blue opto-isolated modules switch ON when IN is LOW
  (active-low). The sketch defaults to `RELAY_ACTIVE_LOW = true`. Before
  connecting any LED, run the Uno with QNX **stopped**. Both relay indicator
  LEDs must be OFF, and they must stay OFF while you press the Uno reset
  button. If they are ON, set `RELAY_ACTIVE_LOW = false` and upload again.
* The Uno's own AVR watchdog (500 ms) resets the board if the sketch hangs.
  During reset the pins float, which leaves typical active-low modules OFF.

## 4. Load side: the two LED bays (power disconnected while wiring)

For **each** channel:

```
 5 V supply (+) ──[fuse 1 A]──> relay COM
                               relay NO ──> 330 Ω ──> LED anode (long leg)
                                                      LED cathode (short leg) ──> 5 V supply (0 V / −)
```

* Use the **NO** (normally open) contact so that a de-energised relay means OFF.
  That makes the watchdog's "release both relays" a real cutoff.
* LED current ≈ (5 V − 2 V) / 330 Ω ≈ 9 mA. The resistor dissipates about 27 mW,
  well within ¼ W.
* The 5 V load supply stays on the contact side only. Do **not** connect it to
  the Uno 5V pin, and power the Pi from its own supply. The relay contacts
  keep the load isolated from the logic.
* Secure and insulate every joint (terminals or solder + heat-shrink).

## 5. Safety notes

* A 10 A supply can heat or melt thin jumper wire on a short circuit, even
  though the LEDs only need about 20 mA in total. Put an inline **1 A fuse**
  in the +5 V lead.
* This prototype switches 5 V indicator LEDs only. Real e-scooter chargers
  run on mains voltage. Do not attach this relay module to mains without a
  properly rated, enclosed and certified design.
* The DHT11 measures **ambient air**, not battery surface temperature. Surface
  temperature, current and air quality need extra instrumentation (MCP9808 or
  probes, INA219, SGP30/ENS160), as the build guide notes.

## 6. Optional: INA219 current sensing

An INA219 in series with a bay's branch (high side, between NO and the
resistor) can confirm "LED current drops to ~0 after cutoff". It is not
required for this build and has no software in this repository yet.

## 7. Bring-up order (matches the guide's build phases)

1. Pi + QNX boots and has network. `ping` works from the laptop.
2. ESP32 frames arrive: `cs_bay1_net` prints `bay1 physical seq=...`.
3. Uno link OK, relays without LEDs: `cs_ctl rearm all`, `cs_ctl trip 1`, and so on.
   Check OFF/OFF, ON/OFF, OFF/ON and ON/ON, and that both are OFF after a Uno reset.
4. Connect the LEDs and repeat step 3.
5. Fault tests and timing (see `TEST_PLAN.md`).

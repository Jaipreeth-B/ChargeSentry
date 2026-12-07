# ChargeSentry: per-bay isolation and controller-loss cutoff on QNX 8.0

In a shared e-scooter charging area, an operator needs to switch off **one**
bay when its readings become unreliable or exceed a limit, without
interrupting the healthy bays. If the controller itself freezes while a bay is
powered, something independent must switch that bay off.

ChargeSentry models both failures on a tabletop:

* **Two 5 V LEDs** stand in for two charging bays.
* **QNX 8.0 on a Raspberry Pi 4B** decides which bay may stay on.
* **Bay 1** is physical: an ESP32 reads a DHT11 and sends samples over the LAN.
* **Bay 2** is simulated: a separate QNX process with its own timer.
* **An Arduino Uno** drives the relays and has independent authority to turn
  both off when QNX stops sending fresh heartbeats.

## What the software does

```
 ESP32+DHT11 --UDP--> cs_bay1_net --\                         /--> serial C,<hb>,<r1>,<r2>*CRC
                                     >-- QNX MsgSend --> cs_isolator (prio 30)        |
 (own timer)          cs_bay2_sim --/        ^            | periodic timer pulse      v
                                             |            | latching decision     Arduino Uno
 operator             cs_ctl ----------------+            | non-blocking logger   (watchdog)
 restarts monitors    cs_supervisor ---------+            v                         | D7/D8
                                                    events.csv                  relays -> LEDs
```

| Process | Role |
|---|---|
| `cs_isolator` | The decision process. It receives numbered samples through **QNX message passing** (`name_attach`/`MsgReceive`). A **periodic timer pulse** checks freshness even when no samples arrive. It trips a bay on **stale data**, **over-temperature**, an **invalid-reading streak**, **monitor failure**, **manual stop**, or **Uno watchdog / link loss**. Every 200 ms, and immediately on any change, it sends the Uno a **changing heartbeat** with both permitted relay states. Trips are **latched**. A new sample never clears a trip; only an operator re-arm with healthy inputs does. Logging runs in a low-priority thread that can drop records but never delays a decision. |
| `cs_bay1_net` | Bay 1 monitor. It receives the ESP32's UDP frames (bay id, session, sequence number, temperature, validity flag, CRC), rejects garbage, and forwards samples to the isolator. |
| `cs_bay2_sim` | Bay 2 monitor (simulated). It runs on its own timer and connection, so it keeps going if Bay 1 loses data. `SIGUSR1` injects high readings and `SIGUSR2` stalls it. |
| `cs_supervisor` | Starts the monitors and restarts them after a crash. A monitor that keeps crashing is reported, and its bay stays disabled. |
| `cs_ctl` | Operator console: `status`, `watch`, `rearm 1\|2\|all`, `trip 1\|2\|all`. |
| `uno_watchdog.ino` | Uno firmware. Only a valid frame with a **new** heartbeat refreshes its timer. On timeout it releases both relays. After boot or a trip it requires an OFF/OFF command before honouring any ON. It also uses the AVR hardware watchdog. |
| `esp32_bay1.ino` | ESP32 firmware: reads the DHT11 every 2 s and sends UDP frames with a random boot session id. |
| `cs_uno_sim`, `cs_fake_esp32` | Simulators for the VirtualBox target and the tests. `cs_uno_sim` compiles the **same** `UnoWatchdogCore.h` as the Uno. |
| `cs_cpuload`, `cs_report` | CPU load for timing trials, and min/mean/max summaries from the event log. |
| `chargesentry` | The single-file starter for the guide's "first run" (simulated clock, 3 s timeout). |

**Decision rules** (all configurable on the `cs_isolator` command line):

* Stale window `--stale-ms` (default 3000; `start_pi.sh` uses 6000). It is
  measured on the isolator's **receive time**. Duplicate or out-of-order
  sequence numbers give no freshness credit. A new session id means the
  producer restarted, and its samples are accepted.
* Over-temperature: trip at `--trip-c` (50.0 °C). Re-arm only below
  `--rearm-c` (45.0 °C), which provides hysteresis.
* `--invalid-streak` (3) consecutive invalid or implausible samples trip the bay.
* Bays start **DISARMED**. Re-arm requires a fresh valid sample, a temperature
  below the re-arm limit, a healthy monitor, and (with a Uno attached) a Uno
  link that is acknowledging and in RUNNING mode.

## Repository layout

```
ChargeSentry/
  include/chargesentry/   protocol, bay_logic, ipc, serial_link, event_log, ...
  src/common/             bay_logic.cpp  ipc.cpp (QNX native + POSIX fallback)  serial_link.cpp  event_log.cpp
  src/isolator/ bay1_net/ bay2_sim/ ctl/ supervisor/ uno_sim/ tools/
  starter/chargesentry_starter.cpp
  firmware/uno_watchdog/  uno_watchdog.ino + UnoWatchdogCore.h (shared with QNX build)
  firmware/esp32_bay1/    esp32_bay1.ino + config.h
  tests/                  unit tests + acceptance_test.sh
  scripts/                start_vbox_sim.sh  start_pi.sh  demo_faults.sh  stop_all.sh
  docs/                   VIRTUALBOX_SETUP.md  HARDWARE_WIRING.md  QNX_KNOWN_ISSUES_IMPACT.md  TEST_PLAN.md
  Makefile  build_qnx.bat
```

## Build

**QNX from Windows** (after running `qnxsdp-env.bat` in the same Command Prompt):

```bat
build_qnx.bat x86_64       :: VirtualBox target -> out\x86_64
build_qnx.bat aarch64le    :: Raspberry Pi 4B   -> out\aarch64le
```

**QNX from a Linux/macOS host** (after `source ~/qnx800/qnxsdp-env.sh`):

```sh
make TARGET=qnx-x86_64
make TARGET=qnx-aarch64le
```

**Dev host (Linux/macOS)**, where the same programs run on a POSIX IPC fallback:

```sh
make && make test && make acceptance
```

## Run

* VirtualBox, no hardware: `./start_vbox_sim.sh`, then `./cs_ctl rearm all`. See
  [docs/VIRTUALBOX_SETUP.md](docs/VIRTUALBOX_SETUP.md).
* Raspberry Pi with the Uno and ESP32: `./start_pi.sh` (as root), then
  `./cs_ctl rearm all`. See [docs/HARDWARE_WIRING.md](docs/HARDWARE_WIRING.md).

## Three-minute demo (build guide sequence)

| Time | Do | Show |
|---|---|---|
| 0:00–0:40 | `./cs_ctl rearm all`, `./cs_ctl watch` | DHT11, both relays, both LEDs lit. Bay 2 marked SIMULATED |
| 0:40–1:30 | `./demo_faults.sh stop-bay1` … `resume-bay1` … `./cs_ctl rearm 1` | Stale timeout. LED 1 dark, LED 2 lit. Trip stays latched until re-arm |
| 1:30–2:20 | `./demo_faults.sh freeze-ctl` | Both LEDs dark after the Uno heartbeat timeout |
| 2:20–3:00 | `./cs_report /tmp/chargesentry_events.csv` | Trial counts and min/mean/max delays, idle vs `cs_cpuload` |

## Verification status

* **Done here (Linux, x86-64):** all programs build with `-Wall -Wextra` and no
  warnings. 105 unit-test checks pass. The 21-step multi-process acceptance
  test passes with the simulators (stale isolation, simulated over-temperature,
  controller freeze and kill → Uno cutoff, latching, re-arm rules, supervisor
  give-up). The starter prints the expected story. The QNX-only code paths and
  both Arduino sketches were syntax-checked against stub headers.
* **Not yet done:** compiling with the real QNX SDP 8.0 `q++`, running on the
  VirtualBox target and the Pi, real relay behaviour, recovery on hardware, and
  physical timing. Treat the first QNX build and the hardware acceptance table
  in [docs/TEST_PLAN.md](docs/TEST_PLAN.md) as the real tests.

## Related open-source work consulted

* [OpenEVSE open_evse](https://github.com/OpenEVSE/open_evse): EV charging
  station firmware. It throttles and shuts down on temperature with separate
  restore thresholds (hysteresis), detects stuck relays, latches hard faults,
  and uses an AVR watchdog. ChargeSentry adopts the hysteresis, latched-fault
  and hardware-watchdog ideas.
* [SmartEVSE 3.5](https://github.com/webdotpulse/SmartEVSE-3.5) and
  [esp32-evse](https://github.com/dzurikmiroslav/esp32-evse/wiki/ESP32-S2-DA):
  ESP32-based chargers with temperature sensors.
* [QNX on GitHub](https://github.com/Qnx) (Raspberry Pi 4 BSP) and
  [qnx-ports/build-files](https://github.com/qnx-ports/build-files) (open-source
  libraries ported to QNX 8.0 aarch64le, Pi 4 as the primary target). No extra
  port was needed. ChargeSentry uses only the QNX C library, libc++ and
  libsocket.
* [QNX 8.0 quick start image for Raspberry Pi 4](https://gitlab.com/qnx/quick-start-images/raspberry-pi-qnx-8.0-quick-start-image).
* QNX docs: [devc-serusb](https://qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/d/devc-serusb.html),
  [Raspberry Pi 4 BSP](https://www.qnx.com/developers/docs/BSP8.0/com.qnx.doc.bsp.nav/topic/bsp.broadcom.rpi4.bcm2711.html).

Safety: this is a 5 V demonstrator. Do not connect it to mains-powered chargers.

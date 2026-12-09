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

You do **not** need any hardware to start. Everything runs in a QNX virtual
machine (VirtualBox) with simulators in place of the Uno and the ESP32.

**Contents**

1. [How it works](#1-how-it-works)
2. [Repository layout](#2-repository-layout)
3. [What you need](#3-what-you-need)
4. [Build](#4-build)
5. [Run on the QNX VirtualBox VM (no hardware)](#5-run-on-the-qnx-virtualbox-vm-no-hardware)
6. [Run the automated acceptance test](#6-run-the-automated-acceptance-test)
7. [Read the results](#7-read-the-results)
8. [Run on the Raspberry Pi with real hardware](#8-run-on-the-raspberry-pi-with-real-hardware)
9. [Run on a Linux or macOS dev machine](#9-run-on-a-linux-or-macos-dev-machine)
10. [Command reference](#10-command-reference)
11. [Modify the software](#11-modify-the-software)
12. [Troubleshooting](#12-troubleshooting)
13. [Verification status](#13-verification-status)
14. [Related open-source work](#14-related-open-source-work)

---

## 1. How it works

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
| `cs_isolator` | The decision process. It receives numbered samples through **QNX message passing** (`name_attach`/`MsgReceive`). A **periodic timer pulse** checks freshness even when no samples arrive. It trips a bay on **stale data**, **over-temperature**, an **invalid-reading streak**, **monitor failure**, **manual stop**, or **Uno watchdog / link loss**. It sends the Uno a **changing heartbeat** with both permitted relay states every 200 ms, and immediately on any change. Trips are **latched**: a new sample never clears a trip, only an operator re-arm with healthy inputs does. Logging runs in a low-priority thread that can drop records but never delays a decision. |
| `cs_bay1_net` | Bay 1 monitor. It receives the ESP32's UDP frames (bay id, session, sequence number, temperature, validity flag, CRC), rejects garbage, and forwards samples to the isolator. |
| `cs_bay2_sim` | Bay 2 monitor (simulated). It has its own timer and connection, so it keeps running if Bay 1 loses data. `SIGUSR1` injects high readings and `SIGUSR2` stalls it. |
| `cs_supervisor` | Starts the monitors and restarts them after a crash. If a monitor keeps crashing, the supervisor reports it and its bay stays disabled. |
| `cs_ctl` | Operator console: `status`, `watch`, `rearm 1\|2\|all`, `trip 1\|2\|all`. |
| `uno_watchdog.ino` | Uno firmware. Only a valid frame with a **new** heartbeat refreshes its timer. On timeout it releases both relays. After boot or a trip it requires an OFF/OFF command before honouring any ON. It also uses the AVR hardware watchdog. |
| `esp32_bay1.ino` | ESP32 firmware: reads the DHT11 every 2 s and sends UDP frames with a random boot session id. |
| `cs_uno_sim`, `cs_fake_esp32` | Simulators for the VirtualBox VM and the tests. `cs_uno_sim` compiles the **same** `UnoWatchdogCore.h` as the Uno. |
| `cs_cpuload`, `cs_report` | CPU load generator for timing trials, and min/mean/max summaries from the event log. |
| `chargesentry` | Single-file starter for a first run: a simulated clock and a 3 s timeout, with no other processes. |

### Decision rules

All of these can be set on the `cs_isolator` command line.

* **Stale data:** `--stale-ms`, default 3000 (`start_pi.sh` uses 6000). The age
  is measured on the isolator's **receive time**. Duplicate or out-of-order
  sequence numbers give no freshness credit. A new session id means the
  producer restarted, so its samples are accepted.
* **Over-temperature:** trips at `--trip-c` (50.0 °C). Re-arm is allowed only
  below `--rearm-c` (45.0 °C), which gives hysteresis.
* **Invalid readings:** `--invalid-streak` (3) consecutive invalid or implausible
  samples trip the bay.
* **Start-up and re-arm:** bays start **DISARMED**. A re-arm needs a fresh valid
  sample, a temperature below the re-arm limit, a healthy monitor and, with a
  Uno attached, a Uno link that is acknowledging and in RUNNING mode.

### Trip reasons in the logs

Each trip reason is a value of `enum class Fault` in
[include/chargesentry/bay_logic.hpp](include/chargesentry/bay_logic.hpp).
`faultName()` turns it into the text that appears in `events.csv`, `cs_ctl`
and `cs_report`.

| Text in logs | Meaning |
|---|---|
| `CONTROLLER_START` | Initial DISARMED state, waiting for an operator re-arm |
| `STALE_DATA` | No fresh valid sample within `--stale-ms` |
| `OVER_TEMP` | Temperature reached `--trip-c` |
| `INVALID_STREAK` | `--invalid-streak` bad samples in a row |
| `MANUAL_STOP` | Operator ran `cs_ctl trip` |
| `MONITOR_FAILED` | The bay's monitor process crashed too often; the supervisor gave up |
| `UNO_WATCHDOG` | The Uno reported it tripped or refused an ON |
| `UNO_LINK_LOST` | No acknowledgement from the Uno within `--uno-ack-timeout-ms` |

Rows for Bay 2 carry the label **SIMULATED**, so simulated data is never
mistaken for a real sensor.

---

## 2. Repository layout

```
ChargeSentry/
  include/chargesentry/   protocol, bay_logic, ipc, serial_link, event_log, args, sched ...
  src/common/             bay_logic.cpp  ipc.cpp (QNX native + POSIX fallback)  serial_link.cpp  event_log.cpp
  src/isolator/           cs_isolator      (decision process)
  src/bay1_net/           cs_bay1_net      (Bay 1 UDP monitor)
  src/bay2_sim/           cs_bay2_sim      (Bay 2 simulated monitor)
  src/supervisor/         cs_supervisor    (starts/restarts monitors)
  src/ctl/                cs_ctl           (operator console)
  src/uno_sim/            cs_uno_sim       (Uno simulator)
  src/tools/              cs_fake_esp32  cs_cpuload  cs_report
  starter/                chargesentry_starter.cpp (single-file first run)
  firmware/uno_watchdog/  uno_watchdog.ino + UnoWatchdogCore.h (shared with the QNX build)
  firmware/esp32_bay1/    esp32_bay1.ino + config.h
  tests/                  unit tests + acceptance_test.sh
  scripts/                start_vbox_sim.sh  start_pi.sh  demo_faults.sh  stop_all.sh
  docs/                   VIRTUALBOX_SETUP.md  HARDWARE_WIRING.md  QNX_KNOWN_ISSUES_IMPACT.md  TEST_PLAN.md
  Makefile  build_qnx.bat  .gitattributes
```

---

## 3. What you need

| For | You need |
|---|---|
| Building for QNX on Windows | **QNX SDP 8.0** (free non-commercial licence from myQNX), installed with QNX Software Center |
| Running without hardware | **Oracle VirtualBox 7.x** and a QNX VM made with `mkqnximage` or the VS Code QNX Toolkit |
| Copying files to the VM | Windows' built-in `ssh` / `scp` (OpenSSH client) |
| Real hardware (later) | Raspberry Pi 4B with the QNX 8.0 Quick Start image, Arduino Uno, 2-channel relay module, 2 LEDs, ESP32 + DHT11 |
| Firmware | Arduino IDE (Uno and ESP32 board support, DHT library) |

The full VirtualBox setup, from installing the SDP to a running VM, is in
[docs/VIRTUALBOX_SETUP.md](docs/VIRTUALBOX_SETUP.md). Two Windows-specific points:

* **Turn off the Windows hypervisor** for VirtualBox to use hardware
  virtualisation. If the VirtualBox window shows a **turtle icon**, VirtualBox
  is running on Hyper-V and QNX can hang at boot. In Windows Security turn off
  *Memory Integrity*. In *Turn Windows features on or off* untick Hyper-V,
  Virtual Machine Platform and Windows Hypervisor Platform. Then, in an admin
  terminal, run `bcdedit /set hypervisorlaunchtype off` and do a full
  **Restart** (not Shut down). This is a security trade-off on your PC. Undo
  it with `bcdedit /set hypervisorlaunchtype auto` and by turning the features
  back on.
* After installing VirtualBox, **reboot once** so its driver (`vboxsup`) loads.

---

## 4. Build

### QNX, from Windows (normal path)

Open a **Command Prompt** (not PowerShell). Load the SDP environment in that
same window, then build:

```bat
C:\path\to\qnx800\qnxsdp-env.bat
cd C:\path\to\ChargeSentry
build_qnx.bat x86_64       :: VirtualBox VM       -> out\x86_64
build_qnx.bat aarch64le    :: Raspberry Pi 4B     -> out\aarch64le
```

`out\<arch>\` then holds every program plus the `scripts\*.sh` files. Copy
`tests\acceptance_test.sh` there too if you want to run the acceptance test on
the target (see [section 6](#6-run-the-automated-acceptance-test)).

### QNX, from a Linux/macOS host

```sh
source ~/qnx800/qnxsdp-env.sh
make TARGET=qnx-x86_64          # -> build/qnx-x86_64
make TARGET=qnx-aarch64le       # -> build/qnx-aarch64le
```

### Build flags you should not remove

* `-D_QNX_SOURCE`: the build uses strict `-std=c++17`, which hides POSIX/QNX
  functions (`clock_gettime`, `sigaction`, `nanosleep` ...) in the QNX headers.
  This define makes them visible again.
* No `-static`: C++ cannot link statically on QNX SDP 8.0 (known issue 2937343).

---

## 5. Run on the QNX VirtualBox VM (no hardware)

In this setup `cs_uno_sim` replaces the Uno (its "LEDs" are lines in a log
file), and `cs_fake_esp32` replaces the ESP32 + DHT11.

### 5.1 Start the VM and find its address

1. Start the QNX VM in VirtualBox and log in on its console as `root`
   (`mkqnximage` default password: `root`).
2. Set a password for the normal user, which you will use over SSH:
   ```sh
   passwd qnxuser
   ```
3. Find the VM's IP address with `ifconfig`. On the host-only network it is
   usually `192.168.56.101`; the examples below use that address.

### 5.2 Connect from Windows

The VirtualBox console has **no copy/paste**. Work from **Windows Terminal or
PowerShell over SSH** instead, where selecting text and right-click/Ctrl+V
work normally.

```powershell
ssh -o MACs=hmac-sha2-256 qnxuser@192.168.56.101
```

* `-o MACs=hmac-sha2-256` avoids the "Corrupted MAC on input" error between
  Windows OpenSSH and the QNX `sshd`.
* `root` cannot log in over SSH. Log in as `qnxuser`, then type `su` if you
  need root.
* Open a second terminal tab with the same command for a second shell
  (for example for `cs_ctl watch`).

To avoid typing the options each time, create `C:\Users\<you>\.ssh\config`:

```
Host qnx
    HostName 192.168.56.101
    User qnxuser
    MACs hmac-sha2-256
```

Then `ssh qnx` and `scp ... qnx:<path>` work.

### 5.3 Copy the programs to the VM

From **PowerShell** on Windows, in the ChargeSentry folder, after
`build_qnx.bat x86_64`:

```powershell
ssh -o MACs=hmac-sha2-256 qnxuser@192.168.56.101 "mkdir -p /data/home/qnxuser/chargesentry"
```
```powershell
scp -o MACs=hmac-sha2-256 (Get-ChildItem out\x86_64\*, tests\acceptance_test.sh).FullName qnxuser@192.168.56.101:/data/home/qnxuser/chargesentry/
```

Run the same `scp` command again after every rebuild.

Then, in the SSH session on the VM:

```sh
cd /data/home/qnxuser/chargesentry
chmod +x cs_* chargesentry *.sh
```

### 5.4 First run: the single-file starter (optional)

```sh
./chargesentry
```

Both bays start OFF and are re-armed at t=1. Bay 1 sends its last sample at
t=2 and turns OFF at t=5 while Bay 2 stays ON. Bay 1 reports again at t=6 but
stays OFF, and turns ON only after the re-arm at t=7.

### 5.5 Start the full system

**Shell 1:**

```sh
./start_vbox_sim.sh        # starts cs_uno_sim, cs_isolator, cs_supervisor (+ both monitors), cs_fake_esp32
sleep 3                    # let the first samples arrive
./cs_ctl status            # both bays DISARMED (CONTROLLER_START)
./cs_ctl rearm all         # both bays ON
```

**Shell 2 (second SSH tab):** live view

```sh
cd /data/home/qnxuser/chargesentry
./cs_ctl watch             # live table; Ctrl+C to leave
```

**Shell 3 (optional):** the simulated LEDs

```sh
tail -f /tmp/cs_uno_sim.log
```

Logs are written to `/tmp`: `cs_isolator.log`, `cs_supervisor.log`,
`cs_uno_sim.log`, `cs_fake_esp32.log` and the CSV event log
`chargesentry_events.csv`. Set `LOG_DIR=/some/dir` before `./start_vbox_sim.sh`
to put them elsewhere.

### 5.6 Inject faults (the three-minute demo)

Run these in shell 1 and watch shell 2:

| Step | Command | What you should see |
|---|---|---|
| 1 | `./demo_faults.sh stop-bay1` | After the stale window (3 s) Bay 1 trips `STALE_DATA`. Bay 2 stays ON |
| 2 | `./demo_faults.sh resume-bay1` | Samples flow again, but Bay 1 **stays OFF** (latched) |
| 3 | `./cs_ctl rearm 1` | Bay 1 is ON again |
| 4 | `./demo_faults.sh hot-bay2` | Only Bay 2 trips `OVER_TEMP` (labelled SIMULATED) |
| 5 | wait a few seconds, then `./cs_ctl rearm 2` | Bay 2 back ON once the reading is below 45 °C |
| 6 | `./demo_faults.sh freeze-ctl` | The isolator is frozen; the Uno simulator releases **both** relays after 1000 ms |
| 7 | `./demo_faults.sh resume-ctl` | Outputs stay OFF (`UNO_LINK_LOST`) |
| 8 | `./cs_ctl rearm all` | Both bays ON again |
| 9 | `./cs_report /tmp/chargesentry_events.csv` | Timing summary of every trip |

Other fault: `./demo_faults.sh kill-ctl` kills the isolator outright. Stop
everything and start again to recover.

For timing under load, run `./cs_cpuload --threads 4 --seconds 60 &` before
repeating the faults, and compare the `cs_report` output with the idle run.

### 5.7 Stop everything

```sh
./stop_all.sh
```

The isolator sends OFF/OFF to the Uno when it is stopped this way.

---

## 6. Run the automated acceptance test

The acceptance test starts every process with short timeouts, injects each
fault and checks the result. It runs 21 checks in six sections:

| Section | Fault | Expected result |
|---|---|---|
| 0 | Start-up | Both bays DISARMED, re-arm turns both ON |
| 1 | Freeze the fake ESP32 | Bay 1 `STALE_DATA`, Bay 2 unaffected, latched until re-arm |
| 2 | Bay 2 hot readings | Bay 2 `OVER_TEMP` only, re-arm refused while hot |
| 3 | Freeze the isolator | Uno simulator cuts both outputs |
| 4 | Kill and restart the isolator | Outputs stay OFF until re-arm |
| 5 | Bay 2 monitor crash loop | Supervisor gives up, Bay 2 `MONITOR_FAILED` |

On the VM, in the folder with the programs:

```sh
./acceptance_test.sh .
```

The argument is the folder that holds `cs_isolator`. If you leave it out, the
script uses its own folder when the programs are next to it, otherwise
`build/host`. A wrong folder stops at once with exit code 2.

The last lines show a `cs_report` summary and
`acceptance: 21 passed, 0 failed`. If a check fails, the test prints which one
and keeps the logs of that run in `/tmp/cs_accept.<pid>/`.

On a Linux/macOS dev machine: `make acceptance`.

---

## 7. Read the results

`cs_report <events.csv>` summarises the CSV event log.

**"Last valid sample → software trip decision (ms)"** lists, per bay and trip
reason, how often the trip happened (`n`) and the age of the bay's last valid
sample when the isolator decided to trip (min/mean/max).

* For `STALE_DATA` this is the key real-time number. With `--stale-ms 1500`,
  a result of 1503 ms means the trip came 3 ms after the deadline.
* For `OVER_TEMP` it is usually 0: the hot sample itself caused the trip.
* For the other reasons it is background information only.

**"Stale detection lag beyond the stale window"** is the stale result minus
the stale window. The freshness check runs on a timer pulse every
`--tick-ms` (100 ms by default, 50 ms in the acceptance test), so that is the
worst case.

**"Output-change command → Uno acknowledged"** is the round trip from the
isolator's command to the Uno's acknowledgement. Over the FIFO link in the VM
it is about 1 ms. Over USB serial to a real Uno it will be several
milliseconds.

**"Physical cutoff (LED dark) is NOT in this log."** Software only knows when
it decided and when the Uno acknowledged. On real hardware, measure the time
until the LED goes dark externally (for example with a slow-motion phone video).
See [docs/TEST_PLAN.md](docs/TEST_PLAN.md).

Timing measured in VirtualBox shows the logic is correct; it is not a timing
result for the Pi.

---

## 8. Run on the Raspberry Pi with real hardware

1. **Wire it:** relays on Uno pins D7/D8, LEDs on the relay outputs, DHT11 on
   ESP32 GPIO4. See [docs/HARDWARE_WIRING.md](docs/HARDWARE_WIRING.md).
2. **Flash the Uno** with `firmware/uno_watchdog/uno_watchdog.ino`. If the
   relays switch ON when they should be OFF, change `RELAY_ACTIVE_LOW` at the
   top of the sketch.
3. **Flash the ESP32** with `firmware/esp32_bay1/esp32_bay1.ino`. Edit
   `config.h` first: Wi-Fi name and password, and `QNX_HOST_IP` = the Pi's IP
   address (give the Pi a DHCP reservation so it does not change).
4. **Prepare the Pi:** write the QNX 8.0 Raspberry Pi 4 Quick Start image to
   a microSD card, boot it on Ethernet and find its IP address. Details are in
   [docs/VIRTUALBOX_SETUP.md](docs/VIRTUALBOX_SETUP.md#9-moving-to-the-raspberry-pi-4b).
5. **Build and copy:** `build_qnx.bat aarch64le`, then copy `out\aarch64le\*`
   to the Pi as in [section 5.3](#53-copy-the-programs-to-the-vm).
6. **Check the Uno's serial port** with the Uno plugged into the Pi:
   ```sh
   ls /dev/serusb*            # expect /dev/serusb1
   pidin ar | grep -i usb     # io-usb-otg and devc-serusb should be running
   ```
7. **Start as root** (root is needed for the isolator's priority 30):
   ```sh
   ./start_pi.sh
   ./cs_ctl rearm all
   ./cs_ctl watch
   ```
   `start_pi.sh` takes overrides: `SERIAL=/dev/serusb2 STALE_MS=6000 ./start_pi.sh`.
8. **Demo:** the same `demo_faults.sh` commands as in
   [section 5.6](#56-inject-faults-the-three-minute-demo). With real hardware
   the LEDs go dark instead of log lines. Unplugging the ESP32 is a real
   stale-data fault.

The hardware acceptance table is in [docs/TEST_PLAN.md](docs/TEST_PLAN.md).

---

## 9. Run on a Linux or macOS dev machine

The same programs build and run on Linux/macOS using a POSIX fallback for the
QNX message passing. This is the quickest loop for changing logic.

```sh
make                 # build everything into build/host
make test            # unit tests (bay logic, Uno watchdog core, frame encoding)
make acceptance      # the 21-check acceptance test
make clean
```

To try the live system: `cd build/host && ./start_vbox_sim.sh`, then use
`cs_ctl` and `demo_faults.sh` as in [section 5](#5-run-on-the-qnx-virtualbox-vm-no-hardware).

Timing and scheduling on Linux say nothing about QNX. Always rerun the
acceptance test on QNX after a change.

---

## 10. Command reference

Every program prints its options with `--help` (except `cs_ctl` and
`cs_report`, which print usage when run without arguments). Options are
`--name value` or `--name=value`.

### `cs_isolator`

| Option | Default | Meaning |
|---|---|---|
| `--stale-ms N` | 3000 | Max age of the last valid sample before `STALE_DATA` |
| `--trip-c T` | 50.0 | Over-temperature trip limit, °C |
| `--rearm-c T` | 45.0 | Re-arm allowed only below this, °C |
| `--invalid-streak N` | 3 | Consecutive invalid samples that trip |
| `--tick-ms N` | 100 | Freshness check period |
| `--hb-ms N` | 200 | Heartbeat / command period to the Uno |
| `--serial SPEC` | none | `/dev/serusb1`, `fifo:/tmp/cs_uno` (simulator) or `none` |
| `--baud N` | 115200 | Serial baud rate |
| `--uno-ack-timeout-ms N` | 1500 | Uno silence that trips ON bays (`UNO_LINK_LOST`) |
| `--log FILE` | chargesentry_events.csv | CSV event log |
| `--prio N` / `--log-prio N` | 30 / 10 | Decision / logger thread priority (0 = leave unchanged) |
| `--name NAME` | chargesentry | QNX service name the monitors connect to |
| `--verbose` | off | Log every accepted sample |
| `--no-safe-exit` | off | On SIGINT/SIGTERM exit without sending OFF/OFF |

### Other programs

| Program | Usage |
|---|---|
| `cs_ctl` | `cs_ctl status` · `cs_ctl watch [ms]` · `cs_ctl rearm 1\|2\|all` · `cs_ctl trip 1\|2\|all` |
| `cs_bay1_net` | `--port 5005` `--bay 1` `--allow <esp32-ip>` (accept only that sender) `--quiet` |
| `cs_bay2_sim` | `--period-ms 1000` `--base-c 31.0` `--swing-c 1.5` `--high-c 72.0` `--high-count 5` `--inject-at-seq N` `--stall-at-seq N` `--invalid-at-seq N` `--quiet`. Signals: `SIGUSR1` hot readings, `SIGUSR2` stall on/off |
| `cs_supervisor` | `--bay1 "<cmd>"` `--bay2 "<cmd>"` `--max-restarts 3` `--window-ms 60000` `--backoff-ms 1000` |
| `cs_uno_sim` | `--link fifo:/tmp/cs_uno` `--timeout-ms 1000` `--state-file <file>` |
| `cs_fake_esp32` | `--host 127.0.0.1` `--port 5005` `--period-ms 2000` `--temp-c 26.0` `--dup-every N` `--invalid-every N` `--quiet` |
| `cs_cpuload` | `--threads 4` `--prio 10` `--seconds 0` (0 = run until stopped) |
| `cs_report` | `cs_report <events.csv>` |

### Scripts

| Script | Purpose |
|---|---|
| `start_vbox_sim.sh` | Start the whole system with simulators (VM or dev machine) |
| `start_pi.sh` | Start on the Pi with the real Uno and ESP32 (as root) |
| `demo_faults.sh` | `stop-bay1` `resume-bay1` `hot-bay2` `freeze-ctl` `resume-ctl` `kill-ctl` |
| `stop_all.sh` | Stop every ChargeSentry process |
| `acceptance_test.sh` | Automated 21-check test (in `tests/`) |

---

## 11. Modify the software

### The edit → build → test loop

1. Edit the source on Windows.
2. Rebuild: `build_qnx.bat x86_64` (in the Command Prompt with the SDP
   environment loaded).
3. Copy to the VM: the `scp` command from [section 5.3](#53-copy-the-programs-to-the-vm).
4. On the VM: `./stop_all.sh`, then `./acceptance_test.sh .`.
5. If you have a Linux/macOS machine or WSL, `make test` there catches logic
   mistakes in seconds before you copy anything.

### Where to change what

| To change | Edit |
|---|---|
| Thresholds and timings (no rebuild) | Command-line options in `scripts/start_vbox_sim.sh` / `scripts/start_pi.sh` (see [section 10](#10-command-reference)) |
| Default values of the options | The `args.num(...)` / `args.real(...)` lines near the top of `main()` in each `src/*/main.cpp` |
| The trip / re-arm rules | `src/common/bay_logic.cpp` (`BayLogic`), with tests in `tests/test_bay_logic.cpp` |
| Add a new trip reason | Add a value to `enum class Fault` in `include/chargesentry/bay_logic.hpp`, give it a name in `faultName()` in `src/common/bay_logic.cpp`, then trip with it in `BayLogic` |
| Message formats between processes | `include/chargesentry/protocol.hpp` (IPC messages, the Uno serial frame) and `include/chargesentry/sensor_frame.hpp` (the ESP32 UDP frame) |
| QNX message passing / timer pulses | `src/common/ipc.cpp` (QNX code and the POSIX fallback side by side) |
| Serial / FIFO link to the Uno | `src/common/serial_link.cpp` |
| The CSV log format | `src/common/event_log.cpp`, and `src/tools/report.cpp` which reads it |
| Uno watchdog behaviour | `firmware/uno_watchdog/UnoWatchdogCore.h`. It is shared by the real Uno and `cs_uno_sim`, so one change covers both. Tests: `tests/test_uno_core.cpp` |
| Uno pins, relay polarity, timeout | Constants at the top of `firmware/uno_watchdog/uno_watchdog.ino` |
| ESP32 Wi-Fi, Pi address, DHT pin, sample rate | `firmware/esp32_bay1/config.h` |
| Simulated Bay 2 behaviour | `src/bay2_sim/main.cpp` |
| Add a new program | Create `src/<name>/main.cpp`, add a `call :build` line in `build_qnx.bat` and a target in `Makefile` (`BINS` plus a dependency line) |

### Rules to keep

* **Keep both IPC paths working.** `ipc.cpp` has a QNX path and a POSIX
  fallback. A change to one usually needs the same change in the other.
* **Never let logging block a decision.** The logger has its own low-priority
  thread and drops records when full. Do not write files from the decision
  loop.
* **Trips stay latched.** Only `cs_ctl rearm` with healthy inputs may turn a
  bay back on.
* **Change the Uno protocol on both sides together**: `protocol.hpp` on QNX and
  `UnoWatchdogCore.h` on the Uno.
* **Line endings:** `.gitattributes` keeps `*.sh` and the `Makefile` in LF.
  A shell script saved with CRLF fails on QNX with "not found". If your editor
  changes this, run `git add --renormalize .`.
* **Shell scripts must stay POSIX `sh`.** QNX runs them with ksh: no bash-only
  syntax.
* Add or update a unit test in `tests/` for every logic change, and rerun the
  acceptance test on QNX.

---

## 12. Troubleshooting

| Symptom | Cause and fix |
|---|---|
| `q++` not recognised | `qnxsdp-env.bat` was not run in the same Command Prompt window |
| `clock_gettime` / `sigaction` undeclared | `-D_QNX_SOURCE` missing from the build flags |
| VirtualBox: VM hangs at the boot loader, turtle icon | The Windows hypervisor is on. See [section 3](#3-what-you-need) |
| VirtualBox fails to start any VM right after install | Reboot so the `vboxsup` driver loads |
| `Corrupted MAC on input` | Add `-o MACs=hmac-sha2-256` to `ssh`/`scp` |
| `Permission denied` on `ssh`/`scp` | Log in as `qnxuser`, not `root`. Set its password with `passwd qnxuser` on the VM console. Run `scp` on **Windows**, not in the QNX shell |
| `./script.sh: not found` although the file exists | CRLF line endings. Re-checkout with the `.gitattributes` in place, rebuild, and copy again |
| `cannot execute` / binary won't start | Wrong architecture (x86_64 for the VM, aarch64le for the Pi) or missing `chmod +x` |
| `ksh: syntax error` | Type one command per line, or separate commands with `;` |
| Acceptance test: almost everything fails | Wrong program folder. Run `./acceptance_test.sh .` in the folder that holds `cs_isolator` |
| `cs_ctl rearm` refused | A re-arm condition is not met: no fresh sample yet (wait 3 s), still hot, monitor failed, or Uno link down. The reply of `cs_ctl rearm` and the `reason` column of `cs_ctl status` say which |
| `/dev/serusb1` missing on the Pi | Uno not plugged in, or `devc-serusb` not running: `pidin ar \| grep -i usb` |

More background: [docs/QNX_KNOWN_ISSUES_IMPACT.md](docs/QNX_KNOWN_ISSUES_IMPACT.md).

---

## 13. Verification status

* **Done on QNX 8.0 (SDP 8.0.6, x86_64, VirtualBox):** all programs build with
  `q++`. The 21-check acceptance test passes with the simulators: stale
  isolation, simulated over-temperature, controller freeze and kill → Uno
  cutoff, latching, re-arm rules and supervisor give-up.
* **Done on Linux x86-64:** all programs build with `-Wall -Wextra` without
  warnings, 105 unit-test checks pass, and the acceptance test passes.
* **Not done yet:** the aarch64le build on the Raspberry Pi, the real Uno and
  ESP32, real relay behaviour, recovery on hardware, and physical cutoff
  timing. The hardware acceptance table in [docs/TEST_PLAN.md](docs/TEST_PLAN.md)
  is the real test.

---

## 14. Related open-source work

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

**Safety:** this is a 5 V demonstrator. Do not connect it to mains-powered chargers.

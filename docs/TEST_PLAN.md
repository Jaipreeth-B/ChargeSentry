# Acceptance tests, timing trials and results sheet

## A. Automated (simulators): passes on Linux

`make acceptance` (or `./tests/acceptance_test.sh build/host`) starts the real
processes with simulators. It uses shortened timeouts: stale 1.5 s, Uno
watchdog 0.8 s, heartbeat 100 ms.

| # | Action | Expected | Result (Linux, simulators) |
|---|---|---|---|
| 0 | Start everything | Both OFF until re-arm | PASS |
| 1 | Stop Bay 1 samples | Bay 1 OFF after stale timeout, Bay 2 stays ON. Stays OFF when samples resume, until re-arm | PASS |
| 2 | Inject high Bay 2 value | Only Bay 2 trips. Log labels input SIMULATED. Re-arm refused while hot | PASS |
| 3 | Freeze controller with both ON | Uno releases both after its timeout. Resumed controller cannot re-energise. Re-arm restores | PASS |
| 4 | Kill and restart controller | Uno cutoff. Restarted controller stays OFF until re-arm | PASS |
| 5 | Bay 2 monitor crash loop | Supervisor gives up. Bay 2 disabled, Bay 1 unaffected. Re-arm refused | PASS |

These results say nothing about QNX scheduling or the physical relays. Run
section B on the real hardware.

## B. Hardware acceptance (build guide table): to perform

| Action | How | Expected observation | Observed |
|---|---|---|---|
| Stop Bay 1 samples | Unplug the ESP32, or `./demo_faults.sh stop-bay1` | LED 1 dark after the stale timeout. LED 2 stays lit | |
| Inject a high Bay 2 test value | `./demo_faults.sh hot-bay2` | Only Bay 2 trips. Log row `...,2,TRIP,OVER_TEMP,SIMULATED,...` | |
| Stop the QNX controller with both LEDs lit | `./demo_faults.sh freeze-ctl` (or `kill-ctl`) | Uno releases both relays after its heartbeat timeout (1000 ms default) | |
| Restore data and restart the controller | `resume-ctl` / `./start_pi.sh` | Tripped outputs stay off until healthy readings and `cs_ctl rearm` | |
| Relay command matrix | `cs_ctl rearm/trip` | OFF/OFF, ON/OFF, OFF/ON, ON/ON all match. Both OFF after a Uno reset | |

## C. Timing trials

Repeat every fault at least 10 times **idle** and 10 times **under load**
(`./cs_cpuload --threads 4 --prio 10` in another shell). Record:

* **Settings:** stale window (`--stale-ms`), Uno `HEARTBEAT_TIMEOUT_MS`, `--hb-ms`, `--tick-ms`.
* **Software decision time:** from the CSV log. `cs_report chargesentry_events.csv`
  gives count, min, mean and max of *last valid sample → trip decision*, and the
  *command → Uno ack* round trip.
* **Physical cutoff time:** from the trip decision (or the final heartbeat for the
  watchdog test) to the LED going dark. Measure with a timing instrument or
  timestamped video. **Report the frame interval** (e.g. 33.3 ms at 30 fps), since
  that bounds the precision.

Choose the stale window **after** measuring the normal ESP32 sample interval
(2 s by default). For example, 3 missed samples gives 6000 ms, the
`start_pi.sh` default.

| Trial set | Load | n | Decision min/mean/max (ms) | Physical cutoff min/mean/max (ms) | Instrument / frame interval |
|---|---|---|---|---|---|
| Bay 1 stale | idle | | | | |
| Bay 1 stale | load | | | | |
| Bay 2 over-temp | idle | | | | |
| Bay 2 over-temp | load | | | | |
| Controller loss → Uno | idle | | | | |
| Controller loss → Uno | load | | | | |

Record results only after running the hardware. The largest observed delay
describes the recorded trials only.

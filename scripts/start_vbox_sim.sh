#!/bin/sh
# Start the whole ChargeSentry system on the QNX VirtualBox target (or any
# host) with NO hardware: cs_uno_sim replaces the Uno, cs_fake_esp32 replaces
# the ESP32 + DHT11. Run from the folder holding the binaries.
#
#   ./start_vbox_sim.sh            then   ./cs_ctl watch     (2nd shell)
#                                         ./cs_ctl rearm all
#   ./stop_all.sh                  to stop everything
D=$(cd "$(dirname "$0")" && pwd)
cd "$D" || exit 1
LOG=${LOG_DIR:-/tmp}

./cs_uno_sim --link fifo:/tmp/cs_uno --timeout-ms 1000 --state-file /tmp/cs_uno_state >"$LOG/cs_uno_sim.log" 2>&1 &
echo "cs_uno_sim     pid $!   (LED view: tail -f $LOG/cs_uno_sim.log)"
./cs_isolator --serial fifo:/tmp/cs_uno --log "$LOG/chargesentry_events.csv" >"$LOG/cs_isolator.log" 2>&1 &
echo "cs_isolator    pid $!   (events: tail -f $LOG/cs_isolator.log)"
sleep 1
./cs_supervisor --bay1 "$D/cs_bay1_net --port 5005 --quiet" --bay2 "$D/cs_bay2_sim --quiet" \
    >"$LOG/cs_supervisor.log" 2>&1 &
echo "cs_supervisor  pid $!"
./cs_fake_esp32 --host 127.0.0.1 --port 5005 --period-ms 2000 --quiet >"$LOG/cs_fake_esp32.log" 2>&1 &
echo "cs_fake_esp32  pid $!"
echo
echo "Wait ~3 s for samples, then: ./cs_ctl rearm all ; ./cs_ctl status"

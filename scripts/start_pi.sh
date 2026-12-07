#!/bin/sh
# Start ChargeSentry on the Raspberry Pi 4B (QNX 8.0) with real hardware:
#   Arduino Uno on USB (/dev/serusb1), ESP32 sending UDP to port 5005.
# Run as root (priority 30 for the isolator) from the folder with the binaries.
#
#   SERIAL=/dev/serusb2 STALE_MS=6000 ./start_pi.sh     (override defaults)
D=$(cd "$(dirname "$0")" && pwd)
cd "$D" || exit 1
LOG=${LOG_DIR:-/tmp}
SERIAL=${SERIAL:-/dev/serusb1}
# Choose the stale window AFTER measuring the ESP32's normal sample interval
# (2 s by default): 3 missed samples -> 6000 ms is a sensible start.
STALE_MS=${STALE_MS:-6000}

if [ ! -e "$SERIAL" ]; then
    echo "$SERIAL not found. Is the Uno plugged in and devc-serusb running?"
    echo "  ls /dev/serusb*      pidin ar | grep -i usb"
    exit 1
fi

./cs_isolator --serial "$SERIAL" --stale-ms "$STALE_MS" --log "$LOG/chargesentry_events.csv" \
    >"$LOG/cs_isolator.log" 2>&1 &
echo "cs_isolator    pid $!   (tail -f $LOG/cs_isolator.log)"
sleep 2   # opening the port resets the Uno; give its bootloader time
./cs_supervisor --bay1 "$D/cs_bay1_net --port 5005 --quiet" --bay2 "$D/cs_bay2_sim --quiet" \
    >"$LOG/cs_supervisor.log" 2>&1 &
echo "cs_supervisor  pid $!"
echo
echo "Then: ./cs_ctl status   ./cs_ctl rearm all   ./cs_ctl watch"

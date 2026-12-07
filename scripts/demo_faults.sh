#!/bin/sh
# Fault-injection helpers for the 3-minute demo. Usage:
#   ./demo_faults.sh stop-bay1      freeze the Bay 1 monitor (no more samples)
#   ./demo_faults.sh resume-bay1    let it continue (trip stays latched)
#   ./demo_faults.sh hot-bay2       inject high SIMULATED Bay 2 readings
#   ./demo_faults.sh freeze-ctl     freeze cs_isolator -> Uno watchdog cutoff
#   ./demo_faults.sh resume-ctl     un-freeze cs_isolator (outputs stay off)
#   ./demo_faults.sh kill-ctl       kill -9 cs_isolator (restart with start_*.sh)
sig() {  # sig <SIGNAL> <process>
    if command -v slay >/dev/null 2>&1; then
        slay -s "$1" -f "$2"
    else
        pkill -"$1" -x "$2"
    fi
}
case "$1" in
    stop-bay1)   sig STOP cs_bay1_net ;;
    resume-bay1) sig CONT cs_bay1_net ;;
    hot-bay2)    sig USR1 cs_bay2_sim ;;
    freeze-ctl)  sig STOP cs_isolator ;;
    resume-ctl)  sig CONT cs_isolator ;;
    kill-ctl)    sig KILL cs_isolator ;;
    *) echo "usage: $0 stop-bay1|resume-bay1|hot-bay2|freeze-ctl|resume-ctl|kill-ctl"; exit 2 ;;
esac
date "+%H:%M:%S  $1 sent"

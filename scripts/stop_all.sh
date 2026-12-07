#!/bin/sh
# Stop every ChargeSentry process. The isolator sends OFF/OFF on SIGTERM.
for p in cs_supervisor cs_fake_esp32 cs_bay1_net cs_bay2_sim cs_isolator cs_uno_sim cs_cpuload; do
    if command -v slay >/dev/null 2>&1; then
        slay -f "$p" 2>/dev/null     # QNX
    else
        pkill -x "$p" 2>/dev/null    # Linux
    fi
done
echo "ChargeSentry processes stopped."

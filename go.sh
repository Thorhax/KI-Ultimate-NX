#!/bin/sh
# from hbmenu: netloader, send the port, keep its output in $1 for $2 seconds
RG=/root/tmp/claudecode/xbox/mortalkombat9/mk9-nx/rig; . $RG/rig.env
python3 $RG/sb.py "click Y" "sleep 2"
timeout ${2:-60} stdbuf -oL ${NXLINK:-nxlink} -a "$SWITCH_IP" -s -p ki-ultimate/ki-port.nro /mnt/frigate_ssd/claude-ext/switch-ext/kiultimate/native/port/out/ki-port.nro > "$1" 2>&1

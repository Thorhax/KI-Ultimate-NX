#!/bin/sh
# walk.sh <prefix> then pairs: "button seconds" ... a picture after each
RG=/root/tmp/claudecode/xbox/mortalkombat9/mk9-nx/rig; p=$1; shift; i=0
for s in "$@"; do set -- $s; [ "$1" = - ] || python3 $RG/sb.py "click $1" >/dev/null; sleep $2; python3 $RG/sb.py shot $p$i.jpg >/dev/null; i=$((i+1)); done
